// Popups and what is built on them (ek_ui.h): context menus, modals, menu
// bars and menus with submenus, dropdowns and the colour picker. A popup is
// a floating box on the screen with a key that doesn't depend on where it is
// built; the core keeps the open ones in a stack (deeper ones are nested:
// submenus) and closes them on presses outside, Escape or the pad's east
// button. Pure, like the core. Unity fragment after ek_ui_text.c.

static s32 ek_ui_popup_index(ek_ui_t *ui, ek_ui_key_t key) {
  for (u32 i = 0; i < ui->popup_count; i++) {
    if (ui->popups[i].key.v == key.v) return (s32)i;
  }
  return -1;
}

static void ek_ui_popup_open_key(ek_ui_t *ui, ek_ui_key_t key, const ek_ui_popup_t *at) {
  s32 open = ek_ui_popup_index(ui, key);
  // From inside popup d, deeper ones close (siblings of the new one); else every popup does.
  u32 base = ui->popup_stack_depth ? ui->popup_stack[ui->popup_stack_depth - 1u] + 1u : 0u;
  if (open >= 0) {
    ek_ui_popup_close_from(ui, (u32)open + 1u);
    return;
  }
  ek_ui_popup_close_from(ui, base);
  if (ui->popup_count == EK_UI_POPUPS) return;
  ek_ui_popup_t a = at ? *at : (ek_ui_popup_t){0};
  if (a.anchor.width == 0.0f && a.anchor.height == 0.0f && a.anchor.x == 0.0f && a.anchor.y == 0.0f && !a.centered) {
    a.anchor = (ek_rect_t){ ui->in.mouse.x, ui->in.mouse.y, 0.0f, 0.0f };
  }
  u32 i = ui->popup_count++;
  ui->popups[i] = (ek_ui_popup_state_t){ .key = key, .at = a, .opener = ui->popup_opener, .nav_back = ui->nav,
                                         .opened = ui->frame_index };
  ui->popup_nav_enter[i] = ui->nav_visible; // opened from the keyboard or a pad: the focus goes in
}

void ek_ui_popup_open(ek_ui_t *ui, sp_str_t key, const ek_ui_popup_t *at) {
  ek_ui_popup_open_key(ui, ek_ui_key_global(key), at);
}

bool ek_ui_popup_is_open(ek_ui_t *ui, sp_str_t key) {
  return ek_ui_popup_index(ui, ek_ui_key_global(key)) >= 0;
}

void ek_ui_popup_close(ek_ui_t *ui) {
  if (ui->popup_stack_depth) ek_ui_popup_close_from(ui, ui->popup_stack[ui->popup_stack_depth - 1u]);
  else if (ui->popup_count) ek_ui_popup_close_from(ui, ui->popup_count - 1u);
}

static bool ek_ui_popup_begin_key(ek_ui_t *ui, ek_ui_key_t key, f32 padding) {
  s32 found = ek_ui_popup_index(ui, key);
  if (found < 0 || ui->popup_stack_depth == EK_UI_POPUPS) return false;
  u32 i = (u32)found;
  ek_ui_popup_state_t *p = &ui->popups[i];
  p->built = ui->frame_index;
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  // Placement from last frame's size: under (or over) the anchor, beside it
  // for submenus, centred for modals; kept on screen.
  u32 last = ek_ui_find(ui, key);
  f32 w = last ? ui->boxes[last].rect.width : 0.0f, h = last ? ui->boxes[last].rect.height : 0.0f;
  f32 sw = ui->in.size.x, sh = ui->in.size.y;
  ek_rect_t a = p->at.anchor;
  f32 x, y;
  if (p->at.centered) {
    x = (sw - w) * 0.5f;
    y = (sh - h) * 0.4f;
  } else if (p->at.right) {
    x = a.x + a.width;
    y = a.y - 4.0f * ui->in.scale;
    if (x + w > sw) x = a.x - w;
  } else {
    x = a.x;
    y = a.y + a.height + (a.height > 0.0f ? 2.0f * ui->in.scale : 0.0f);
    if (y + h > sh && a.y - h >= 0.0f) y = a.y - h - 2.0f * ui->in.scale;
  }
  x = EK_CLAMP(x, 0.0f, EK_MAX(sw - w, 0.0f));
  y = EK_CLAMP(y, 0.0f, EK_MAX(sh - h, 0.0f));
  f32 k = 1.0f / ui->in.scale;
  s32 z = EK_UI_POPUP_Z + (s32)i * 16;
  if (p->at.modal) { // shade the screen; presses on it go nowhere
    ek_ui_box_begin_key(ui, ek_ui_key_mix(key, "##shade"), sp_str_lit("##shade"), &(ek_ui_box_desc_t){
      .width = EK_UI_PERCENT(1), .height = EK_UI_PERCENT(1), .background = t->modal_shade, .flags = EK_UI_CLICKABLE,
      .kind = EK_UI_KIND_MODAL_SHADE, .floating = { .kind = EK_UI_FLOAT_SCREEN, .z = z - 1 } });
    ek_ui_box_end(ui);
  }
  f32 min_w = p->at.width > 0.0f ? p->at.width : (p->at.right ? 0.0f : a.width * k);
  ek_ui_box_begin_key(ui, key, sp_str_lit("##popup"), &(ek_ui_box_desc_t){
    .width = p->at.width > 0.0f ? EK_UI_FIXED(p->at.width) : EK_UI_FIT(.min = min_w), .direction = EK_UI_COLUMN,
    .padding = EK_UI_PAD(padding), .gap = 1, .radius = t->window_radius, .background = t->floating_background, .blur = t->blur,
    .border = t->floating_border, .border_width = 1, .shadow = t->shadow_size, .kind = EK_UI_KIND_POPUP,
    .flags = EK_UI_NAV_GROUP | EK_UI_OPAQUE | EK_UI_POP_IN,
    .floating = { .kind = EK_UI_FLOAT_SCREEN, .offset = { x * k, y * k }, .z = z } });
  ui->popup_stack[ui->popup_stack_depth++] = i;
  ui->popup_nav_first[i] = (ek_ui_key_t){0};
  ui->popup_building = i + 1u;
  return true;
}

bool ek_ui_popup_begin(ek_ui_t *ui, sp_str_t key) {
  return ek_ui_popup_begin_key(ui, ek_ui_key_global(key), 4.0f);
}

void ek_ui_popup_end(ek_ui_t *ui) {
  EK_ASSERT(ui->popup_stack_depth && "ek_ui_popup_end without a begin");
  if (!ui->popup_stack_depth) return;
  u32 i = ui->popup_stack[--ui->popup_stack_depth];
  ek_ui_box_end(ui);
  // Opened from the keyboard or a pad: the focus goes to its first stop.
  if (i < ui->popup_count && ui->popup_nav_enter[i] && ui->popup_nav_first[i].v) {
    ek_ui_nav_set(ui, ui->popup_nav_first[i]);
    ui->nav_visible = true;
    ui->popup_nav_enter[i] = false;
  }
  ui->popup_building = ui->popup_stack_depth ? ui->popup_stack[ui->popup_stack_depth - 1u] + 1u : 0u;
}

bool ek_ui_context_begin(ek_ui_t *ui, ek_ui_signal_t on) {
  if (!on.box || !on.box->key.v) return false;
  ek_ui_key_t key = ek_ui_key_mix(on.box->key, "##context");
  bool by_pad = on.focused && (ui->in.nav & EK_UI_NAV_MENU) && !ui->focus.v;
  if (on.right_clicked || by_pad) {
    ui->popup_opener = (ek_ui_key_t){0}; // a right click on it again opens it again, not closes
    ek_rect_t r = on.box->rect;
    ek_ui_popup_open_key(ui, key, by_pad ? &(ek_ui_popup_t){ .anchor = r } : NULL);
  }
  return ek_ui_popup_begin_key(ui, key, 4.0f);
}

void ek_ui_context_end(ek_ui_t *ui) {
  ek_ui_popup_end(ui);
}

bool ek_ui_modal_begin(ek_ui_t *ui, sp_str_t title, f32 width) {
  ek_ui_key_t key = ek_ui_key_global(title);
  s32 i = ek_ui_popup_index(ui, key);
  if (i < 0) return false;
  ui->popups[i].at.modal = ui->popups[i].at.centered = true;
  ui->popups[i].at.width = width;
  if (!ek_ui_popup_begin_key(ui, key, 0.0f)) return false;
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_box_begin(ui, sp_str_lit("##title"), &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .height = EK_UI_FIXED(ek_ui_row_h(ui) + 4), .padding = EK_UI_PAD_XY(12, 0),
    .align_y = EK_UI_ALIGN_CENTER, .background = t->background_alt, .radii = { t->window_radius, t->window_radius, 0, 0 },
    .kind = EK_UI_KIND_TITLE });
  ek_ui_text_box(ui, (sp_str_t){0}, ek_ui_display(title), NULL, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
  ek_ui_box_end(ui);
  ek_ui_separator(ui);
  ek_ui_box_begin(ui, sp_str_lit("##body"), &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .direction = EK_UI_COLUMN, .padding = EK_UI_PAD(14), .gap = t->gap });
  return true;
}

void ek_ui_modal_end(ek_ui_t *ui) {
  ek_ui_box_end(ui);
  ek_ui_popup_end(ui);
}

// ---------------------------------------------------------------------------
// Menus

void ek_ui_menu_bar_begin(ek_ui_t *ui) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_box_t *bar = ek_ui_box_begin(ui, sp_str_lit("##menubar"), &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .height = EK_UI_FIXED(ek_ui_row_h(ui) + 2), .padding = EK_UI_PAD_XY(4, 0), .gap = 0,
    .align_y = EK_UI_ALIGN_CENTER, .background = t->background_alt, .kind = EK_UI_KIND_MENU_BAR });
  ui->menu_bar = (u32)(bar - ui->boxes);
}

void ek_ui_menu_bar_end(ek_ui_t *ui) {
  ek_ui_box_end(ui);
  ui->menu_bar = 0;
}

// A menu's row (items and submenus): [mark][label][shortcut or arrow].
static ek_ui_box_t *ek_ui_menu_row(ek_ui_t *ui, sp_str_t label, ek_ui_icon_t mark, f32 mark_t, const char *right,
                                   bool arrow, bool disabled, ek_ui_signal_t *s) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_box_t *row = ek_ui_box_begin(ui, label, &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(.min = 180), .height = EK_UI_FIXED(ek_ui_row_h(ui)), .padding = EK_UI_PAD_XY(6, 0), .gap = 8,
    .radius = t->radius, .align_y = EK_UI_ALIGN_CENTER, .kind = EK_UI_KIND_MENU_ITEM,
    .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_HOT_EFFECTS | (disabled ? EK_UI_DISABLED : 0u) });
  *s = ek_ui_signal(ui, row);
  ek_color_t fg = disabled ? t->text_weak : t->text;
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(14), .height = EK_UI_FIXED(14), .icon = mark, .icon_t = mark_t, .icon_color = fg, .kind = EK_UI_KIND_ICON });
  ek_ui_box_end(ui);
  ek_ui_text_box(ui, (sp_str_t){0}, ek_ui_display(label), &(ek_ui_text_style_t){ .color = fg },
                 &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
  ek_ui_spacer(ui);
  if (right && right[0]) {
    ek_ui_text_box(ui, (sp_str_t){0}, sp_cstr_as_str(right), &(ek_ui_text_style_t){ .color = t->text_weak },
                   &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP, .padding = { 16, 0, 0, 0 } });
  }
  if (arrow) {
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(10), .height = EK_UI_FIXED(10), .icon = EK_UI_ICON_CHEVRON, .icon_color = t->text_weak, .kind = EK_UI_KIND_ICON });
    ek_ui_box_end(ui);
  }
  // Hovering a row closes submenus opened from its siblings.
  if (s->hovered && ui->popup_stack_depth) {
    u32 depth = ui->popup_stack[ui->popup_stack_depth - 1u];
    if (ui->popup_count > depth + 1u && !arrow) ek_ui_popup_close_from(ui, depth + 1u);
  }
  return row;
}

bool ek_ui_menu_begin(ek_ui_t *ui, sp_str_t label) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  bool in_bar = ui->menu_bar && ui->stack[ui->depth - 1u] == ui->menu_bar;
  ek_ui_key_t key;
  if (in_bar) {
    ek_ui_box_t *b = ek_ui_box_begin(ui, label, &(ek_ui_box_desc_t){
      .height = EK_UI_FIXED(ek_ui_row_h(ui) - 2), .padding = EK_UI_PAD_XY(10, 0), .align_y = EK_UI_ALIGN_CENTER,
      .radius = t->radius, .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_HOT_EFFECTS, .kind = EK_UI_KIND_MENU_BUTTON });
    ek_ui_signal_t s = ek_ui_signal(ui, b);
    ek_ui_text_box(ui, (sp_str_t){0}, ek_ui_display(label), NULL, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
    ek_ui_box_end(ui);
    key = ek_ui_key_mix(b->key, "##menu");
    s32 open = ek_ui_popup_index(ui, key);
    bool other_open = ui->popup_count && open < 0 && ui->popups[0].opener.v && ui->boxes[ek_ui_find(ui, ui->popups[0].opener)].parent == ui->menu_bar;
    if (open >= 0) b->desc.flags |= EK_UI_SELECTED, b->desc.background = t->background_pop;
    if ((s.pressed && open < 0) || (s.hovered && other_open)) {
      ui->popup_opener = b->key;
      ek_ui_popup_open_key(ui, key, &(ek_ui_popup_t){ .anchor = b->rect });
    } else if (s.pressed && open >= 0) {
      ek_ui_popup_close_from(ui, (u32)open);
    }
  } else {
    ek_ui_key_t row_key = ek_ui_key(ui, label);
    s32 open = ek_ui_popup_index(ui, ek_ui_key_mix(row_key, "##menu"));
    ek_ui_signal_t s;
    ek_ui_box_t *row = ek_ui_menu_row(ui, label, EK_UI_ICON_NONE, 0.0f, NULL, true, false, &s);
    ek_ui_box_end(ui);
    key = ek_ui_key_mix(row->key, "##menu");
    if (open >= 0) row->desc.flags |= EK_UI_SELECTED, row->desc.background = t->background_pop;
    u32 nav = ek_ui_nav_keys(ui, row);
    if (open < 0 && (s.hovered || s.clicked || (nav & EK_UI_NAV_RIGHT))) {
      ui->popup_opener = row->key;
      ek_ui_popup_open_key(ui, key, &(ek_ui_popup_t){ .anchor = row->rect, .right = true });
      if (nav & (EK_UI_NAV_RIGHT | EK_UI_NAV_ACTIVATE)) ui->popup_nav_enter[ui->popup_count - 1u] = true;
    }
  }
  return ek_ui_popup_begin_key(ui, key, 4.0f);
}

void ek_ui_menu_end(ek_ui_t *ui) {
  // Left (from the keyboard or a pad) in a submenu goes back to its parent.
  if (ui->popup_stack_depth > 0) {
    u32 i = ui->popup_stack[ui->popup_stack_depth - 1u];
    if (i > 0 && i + 1u == ui->popup_count && (ui->in.nav & EK_UI_NAV_LEFT) && ui->nav_visible && !ui->focus.v) {
      ek_ui_key_t back = ui->popups[i].nav_back;
      ek_ui_popup_end(ui);
      ek_ui_popup_close_from(ui, i);
      if (back.v) ek_ui_nav_set(ui, back);
      return;
    }
  }
  ek_ui_popup_end(ui);
}

bool ek_ui_menu_item(ek_ui_t *ui, sp_str_t label, const ek_ui_menu_item_t *opts) {
  ek_ui_menu_item_t o = opts ? *opts : (ek_ui_menu_item_t){0};
  ek_ui_icon_t mark = o.checked ? EK_UI_ICON_CHECK : o.icon;
  f32 mark_t = o.checked ? (*o.checked ? 1.0f : 0.0f) : 1.0f;
  ek_ui_signal_t s;
  ek_ui_menu_row(ui, label, mark, mark_t, o.shortcut, false, o.disabled, &s);
  ek_ui_box_end(ui);
  if (s.clicked && !o.disabled) {
    if (o.checked) *o.checked = !*o.checked;
    ek_ui_popup_close_from(ui, 0); // a choice closes every menu
    return true;
  }
  return false;
}

// ---------------------------------------------------------------------------
// Dropdowns

ek_ui_signal_t ek_ui_dropdown(ek_ui_t *ui, sp_str_t label, const char *const *items, u32 count, u32 *selected) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  u32 sel = selected ? *selected : 0u;
  ek_ui_box_begin(ui, label, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .gap = t->gap, .align_y = EK_UI_ALIGN_CENTER });
  ek_ui_label_left(ui, ek_ui_display(label));
  ek_ui_box_t *b = ek_ui_box_begin(ui, sp_str_lit("##button"), &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(.min = 48), .height = EK_UI_FIXED(ek_ui_row_h(ui)), .padding = EK_UI_PAD_XY(8, 0), .gap = 6,
    .radius = t->radius, .background = t->button, .border = t->border, .border_width = t->border_width,
    .align_y = EK_UI_ALIGN_CENTER, .flags = EK_UI_PRESSABLE, .kind = EK_UI_KIND_DROPDOWN, .cursor = EK_CURSOR_HAND });
  ek_ui_signal_t s = ek_ui_signal(ui, b);
  ek_ui_key_t key = ek_ui_key_mix(b->key, "##list");
  s32 open = ek_ui_popup_index(ui, key);
  if (s.pressed) {
    if (open >= 0) ek_ui_popup_close_from(ui, (u32)open);
    else ek_ui_popup_open_key(ui, key, &(ek_ui_popup_t){ .anchor = b->rect });
  }
  f32 turned = ek_ui_animate(ui, b, open >= 0 ? 1.0f : 0.0f);
  ek_ui_text_box(ui, (sp_str_t){0}, sel < count && items ? sp_cstr_as_str(items[sel]) : (sp_str_t){0}, NULL,
                 &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
  ek_ui_spacer(ui);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(10), .height = EK_UI_FIXED(10), .icon = EK_UI_ICON_CHEVRON, .icon_t = 1.0f + 2.0f * turned,
    .icon_color = t->text_weak, .kind = EK_UI_KIND_ICON });
  ek_ui_box_end(ui);
  if (ek_ui_popup_begin_key(ui, key, 3.0f)) {
    // The list scrolls past 12 rows.
    f32 row_h = ek_ui_row_h(ui);
    ek_ui_scroll_begin(ui, sp_str_lit("##items"), &(ek_ui_box_desc_t){
      .width = EK_UI_GROW(), .height = count > 12 ? EK_UI_FIXED(row_h * 12.0f) : EK_UI_FIT(), .direction = EK_UI_COLUMN,
      .scroll_y = count > 12 });
    for (u32 i = 0; i < count; i++) {
      c8 kbuf[24];
      sp_str_r k = sp_fmt_buf(kbuf, sizeof(kbuf), "##{}", sp_fmt_uint(i));
      ek_ui_key_t rk = ek_ui_key(ui, k.err ? (sp_str_t){0} : k.value);
      ek_ui_signal_t rs = ek_ui_row_impl(ui, rk, sp_str_lit("##item"), sp_cstr_as_str(items[i]),
                                         i == sel ? EK_UI_ICON_CHECK : EK_UI_ICON_NONE, i == sel, 0.0f, NULL);
      if (i == sel && ui->popup_nav_enter[ui->popup_stack[ui->popup_stack_depth - 1u]]) ui->popup_nav_first[ui->popup_stack[ui->popup_stack_depth - 1u]] = rk;
      if (rs.clicked) {
        sel = i;
        s.changed = selected && *selected != i;
        if (selected) *selected = i;
        ek_ui_popup_close_from(ui, (u32)EK_MAX(ek_ui_popup_index(ui, key), 0));
        ek_ui_nav_set(ui, b->key);
      }
    }
    ek_ui_scroll_end(ui);
    ek_ui_popup_end(ui);
  }
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  return s;
}

// ---------------------------------------------------------------------------
// The colour picker: saturation and value in a square (its corners are white,
// the hue, black and black: bilinear is exact), hue in a bar of six
// gradients, then RGBA drags (for keys and pads) and a hex field.

static void ek_ui_rgb_to_hsv(ek_color_t c, f32 *h, f32 *s, f32 *v) {
  f32 r = (f32)c.r / 255.0f, g = (f32)c.g / 255.0f, b = (f32)c.b / 255.0f;
  f32 mx = EK_MAX(r, EK_MAX(g, b)), mn = EK_MIN(r, EK_MIN(g, b)), d = mx - mn;
  *v = mx;
  *s = mx > 0.0f ? d / mx : 0.0f;
  if (d <= 0.0f) return; // grey: the hue stays what it was
  f32 hh = mx == r ? (g - b) / d : mx == g ? 2.0f + (b - r) / d : 4.0f + (r - g) / d;
  hh /= 6.0f;
  *h = hh < 0.0f ? hh + 1.0f : hh;
}

static ek_color_t ek_ui_hsv_to_rgb(f32 h, f32 s, f32 v, u8 a) {
  f32 hh = (h - ek_floorf(h)) * 6.0f;
  f32 f = hh - ek_floorf(hh), p = v * (1.0f - s), q = v * (1.0f - s * f), t = v * (1.0f - s * (1.0f - f));
  f32 r, g, b;
  switch ((u32)hh % 6u) {
    case 0: r = v, g = t, b = p; break;
    case 1: r = q, g = v, b = p; break;
    case 2: r = p, g = v, b = t; break;
    case 3: r = p, g = q, b = v; break;
    case 4: r = t, g = p, b = v; break;
    default: r = v, g = p, b = q; break;
  }
  return (ek_color_t){ (u8)(r * 255.0f + 0.5f), (u8)(g * 255.0f + 0.5f), (u8)(b * 255.0f + 0.5f), a };
}

ek_ui_signal_t ek_ui_color(ek_ui_t *ui, sp_str_t label, ek_color_t *color) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_color_t c = color ? *color : (ek_color_t){0};
  ek_ui_box_begin(ui, label, &(ek_ui_box_desc_t){ .gap = t->gap, .align_y = EK_UI_ALIGN_CENTER });
  ek_ui_box_t *sw = ek_ui_box_begin(ui, sp_str_lit("##swatch"), &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(40), .height = EK_UI_FIXED(ek_ui_row_h(ui)), .radius = t->radius,
    .background = (ek_color_t){ c.r, c.g, c.b, 255 }, .border = t->border, .border_width = t->border_width,
    .flags = EK_UI_PRESSABLE, .kind = EK_UI_KIND_SWATCH, .cursor = EK_CURSOR_HAND });
  ek_ui_signal_t s = ek_ui_signal(ui, sw);
  // Alpha shows as the swatch's right third.
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_PERCENT(0.33f), .height = EK_UI_GROW(), .background = c, .radii = { 0, t->radius, t->radius, 0 },
    .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_RIGHT_TOP, .to = EK_UI_RIGHT_TOP } });
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  sp_str_t text = ek_ui_display(label);
  if (text.len) ek_ui_text_box(ui, (sp_str_t){0}, text, NULL, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
  ek_ui_key_t key = ek_ui_key_mix(sw->key, "##picker");
  s32 open = ek_ui_popup_index(ui, key);
  if (s.pressed) {
    if (open >= 0) ek_ui_popup_close_from(ui, (u32)open);
    else {
      ek_ui_popup_open_key(ui, key, &(ek_ui_popup_t){ .anchor = sw->rect });
      ui->color_hex[0] = 0;
    }
  }
  if (ek_ui_popup_begin_key(ui, key, 8.0f)) {
    ek_ui_box_t *panel = ek_ui_box_begin(ui, sp_str_lit("##hsv"), &(ek_ui_box_desc_t){ .gap = 8 });
    f32 h = panel->frames > 1 ? panel->fvalue : 0.0f, sat = 0.0f, val = 0.0f;
    ek_ui_rgb_to_hsv(c, &h, &sat, &val);
    const f32 size = 160.0f;
    ek_ui_box_t *sq = ek_ui_box_begin(ui, sp_str_lit("##sv"), &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(size), .height = EK_UI_FIXED(size), .radius = 3,
      .corners = { { 255, 255, 255, 255 }, ek_ui_hsv_to_rgb(h, 1.0f, 1.0f, 255), { 0, 0, 0, 255 }, { 0, 0, 0, 255 } },
      .flags = EK_UI_CLICKABLE, .kind = EK_UI_KIND_SWATCH, .cursor = EK_CURSOR_CROSSHAIR });
    ek_ui_signal_t ss = ek_ui_signal(ui, sq);
    if ((ss.pressed || ss.down) && sq->rect.width > 0.0f) {
      sat = EK_CLAMP(ss.mouse.x / sq->rect.width, 0.0f, 1.0f);
      val = 1.0f - EK_CLAMP(ss.mouse.y / sq->rect.height, 0.0f, 1.0f);
      s.changed = true;
    }
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(12), .height = EK_UI_FIXED(12), .radius = 6, .border = { 255, 255, 255, 255 }, .border_width = 2,
      .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_CENTER, .to = EK_UI_LEFT_TOP, .offset = { sat * size, (1.0f - val) * size } } });
    ek_ui_box_end(ui);
    ek_ui_box_end(ui);
    // The hue bar: six gradients down from red.
    ek_ui_box_t *bar = ek_ui_box_begin(ui, sp_str_lit("##hue"), &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(16), .height = EK_UI_FIXED(size), .direction = EK_UI_COLUMN, .flags = EK_UI_CLICKABLE,
      .kind = EK_UI_KIND_SWATCH, .cursor = EK_CURSOR_RESIZE_NS });
    ek_ui_signal_t hs = ek_ui_signal(ui, bar);
    if ((hs.pressed || hs.down) && bar->rect.height > 0.0f) {
      h = EK_CLAMP(hs.mouse.y / bar->rect.height, 0.0f, 0.9999f);
      s.changed = true;
    }
    for (u32 i = 0; i < 6; i++) {
      ek_color_t a = ek_ui_hsv_to_rgb((f32)i / 6.0f, 1.0f, 1.0f, 255), b = ek_ui_hsv_to_rgb((f32)(i + 1u) / 6.0f, 1.0f, 1.0f, 255);
      ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .height = EK_UI_FIXED(size / 6.0f), .corners = { a, a, b, b } });
      ek_ui_box_end(ui);
    }
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(20), .height = EK_UI_FIXED(4), .radius = 2, .border = { 255, 255, 255, 255 }, .border_width = 1.5f,
      .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_CENTER, .to = EK_UI_CENTER_TOP, .offset = { 0, h * size } } });
    ek_ui_box_end(ui);
    ek_ui_box_end(ui);
    panel->fvalue = h;
    ek_ui_box_end(ui);
    if (s.changed) c = ek_ui_hsv_to_rgb(h, sat, val, c.a);
    // Exact channels, for keys and pads.
    s32 ch[4] = { c.r, c.g, c.b, c.a };
    const char *names[4] = { "R", "G", "B", "A" };
    for (u32 i = 0; i < 4; i++) {
      if (ek_ui_drag_s32(ui, sp_cstr_as_str(names[i]), &ch[i], 0.5f, 0, 255).changed) s.changed = true;
    }
    c = (ek_color_t){ (u8)ch[0], (u8)ch[1], (u8)ch[2], (u8)ch[3] };
    // Hex: shows the colour, takes one typed in.
    c8 *hex = ui->color_hex;
    ek_ui_signal_t fs = ek_ui_text_field(ui, sp_str_lit("#rrggbbaa##hex"), hex, sizeof(ui->color_hex));
    if (!fs.focused || s.changed) {
      const c8 *digits = "0123456789abcdef";
      u8 v[4] = { c.r, c.g, c.b, c.a };
      for (u32 i = 0; i < 4; i++) {
        hex[i * 2u] = digits[v[i] >> 4];
        hex[i * 2u + 1u] = digits[v[i] & 15u];
      }
      hex[8] = 0;
    } else if (fs.changed) {
      ek_color_t parsed;
      c8 with_hash[20] = { '#' };
      u32 n = 0;
      while (n < 16u && hex[n]) {
        with_hash[n + 1u] = hex[n];
        n++;
      }
      if (ek_svg_color((sp_str_t){ hex[0] == '#' ? hex : with_hash, hex[0] == '#' ? n : n + 1u }, &parsed)) {
        c = parsed;
        s.changed = true;
      }
    }
    ek_ui_popup_end(ui);
  }
  if (s.changed && color) *color = c;
  ek_ui_box_end(ui);
  return s;
}
