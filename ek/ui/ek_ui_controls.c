// Controls for apps (ek_ui.h): tones, sized and bold text, cards, metrics,
// badges, chips, avatars, a segmented control, sidebar items, a stepper,
// stars, alerts, a calendar, toasts and a command palette. What app
// screens are made of, built from boxes like the other widgets and skinned by kind. Pure, like the core. Unity fragment
// after ek_ui_table.c.

#define EK_UI_TOAST_LIFE 4.0f  // seconds of game time on screen
#define EK_UI_TOAST_FADE 0.25f // the last of them, fading

ek_color_t ek_ui_tone_color(ek_ui_t *ui, ek_ui_tone_t tone) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  switch (tone) {
    case EK_UI_TONE_ACCENT: return t->accent;
    case EK_UI_TONE_INFO: return t->text_link;
    case EK_UI_TONE_GOOD: return t->text_good;
    case EK_UI_TONE_WARN: return t->text_warn;
    case EK_UI_TONE_BAD: return t->text_bad;
    case EK_UI_TONE_VIOLET: return EK_COLOR(0x9d, 0x83, 0xf2, 255);
    case EK_UI_TONE_NEUTRAL: break;
  }
  return t->text_weak;
}

static bool ek_ui_color_set(ek_color_t c) {
  return (c.r | c.g | c.b | c.a) != 0;
}

ek_ui_box_t *ek_ui_label_pro(ek_ui_t *ui, sp_str_t text, const ek_ui_label_t *opts) {
  ek_ui_label_t o = opts ? *opts : (ek_ui_label_t){0};
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_color_t c = o.color;
  if (!ek_ui_color_set(c)) c = o.tone != EK_UI_TONE_NEUTRAL ? ek_ui_tone_color(ui, o.tone) : (o.weak ? t->text_weak : t->text);
  ek_ui_text_style_t st = { .font = o.bold ? t->bold_font : t->font, .size = t->font_size * (o.scale > 0.0f ? o.scale : 1.0f),
                            .color = c, .align = o.align };
  u32 flags = (o.ellipsis ? (u32)EK_UI_ELLIPSIS : 0u) | (o.no_wrap ? (u32)EK_UI_NO_WRAP : 0u);
  return ek_ui_text_box(ui, (sp_str_t){0}, text, &st, &(ek_ui_box_desc_t){ .width = o.width, .flags = flags });
}

void ek_ui_title(ek_ui_t *ui, sp_str_t text) {
  ek_ui_label_pro(ui, text, &(ek_ui_label_t){ .scale = 1.75f, .bold = true });
}

// ---------------------------------------------------------------------------
// Cards and metrics

static bool ek_ui_size_zero(ek_ui_size_t s) {
  return s.kind == EK_UI_SIZE_FIT && s.value == 0.0f && s.min == 0.0f && s.max == 0.0f;
}

ek_ui_box_t *ek_ui_card_begin(ek_ui_t *ui, sp_str_t key, const ek_ui_card_t *opts) {
  ek_ui_card_t o = opts ? *opts : (ek_ui_card_t){0};
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  f32 pad = o.padding > 0.0f ? o.padding : t->padding * 2.0f;
  f32 gap = o.gap > 0.0f ? o.gap : t->gap * 2.0f;
  ek_ui_box_t *b = ek_ui_box_begin(ui, key, &(ek_ui_box_desc_t){
    .width = ek_ui_size_zero(o.width) ? EK_UI_GROW() : o.width, .height = o.height, .direction = EK_UI_COLUMN,
    .padding = EK_UI_PAD(pad), .gap = gap, .background = t->background, .border = t->border,
    .border_width = t->border_width, .radius = t->window_radius, .kind = EK_UI_KIND_CARD });
  if (o.title || o.subtitle) {
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .direction = EK_UI_COLUMN, .gap = 3 });
    if (o.title) ek_ui_label_pro(ui, sp_cstr_as_str(o.title), &(ek_ui_label_t){ .scale = 1.05f, .bold = true });
    if (o.subtitle) ek_ui_label_pro(ui, sp_cstr_as_str(o.subtitle), &(ek_ui_label_t){ .weak = true });
    ek_ui_box_end(ui);
  }
  // A row card: the children go in a row under the title (closed by card_end).
  EK_ASSERT(ui->card_depth < EK_UI_CARDS && "ui cards nested too deep");
  bool row = o.row && ui->card_depth < EK_UI_CARDS;
  if (ui->card_depth < EK_UI_CARDS) ui->card_rows[ui->card_depth++] = row;
  if (row) {
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .height = EK_UI_GROW(), .gap = gap });
  }
  return b;
}

void ek_ui_card_end(ek_ui_t *ui) {
  EK_ASSERT(ui->card_depth && "ek_ui_card_end without a begin");
  if (ui->card_depth && ui->card_rows[--ui->card_depth]) ek_ui_box_end(ui);
  ek_ui_box_end(ui);
}

void ek_ui_metric(ek_ui_t *ui, sp_str_t label, sp_str_t value, sp_str_t delta, ek_ui_tone_t tone) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .direction = EK_UI_COLUMN, .gap = 6 });
  ek_ui_label_pro(ui, label, &(ek_ui_label_t){ .weak = true, .no_wrap = true });
  ek_ui_label_pro(ui, value, &(ek_ui_label_t){ .scale = 2.1f, .bold = true, .no_wrap = true });
  if (delta.len) {
    ek_color_t c = ek_ui_tone_color(ui, tone);
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .gap = 5, .align_y = EK_UI_ALIGN_CENTER });
    bool down = delta.data[0] == '-';
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(t->font_size), .height = EK_UI_FIXED(t->font_size), .icon = down ? EK_UI_ICON_TREND_DOWN : EK_UI_ICON_TREND_UP,
      .icon_t = 1, .icon_color = c, .kind = EK_UI_KIND_ICON });
    ek_ui_box_end(ui);
    ek_ui_label_pro(ui, delta, &(ek_ui_label_t){ .color = c, .scale = 0.95f, .no_wrap = true });
    ek_ui_box_end(ui);
  }
  ek_ui_box_end(ui);
}

// ---------------------------------------------------------------------------
// Badges, chips, avatars

void ek_ui_badge_pro(ek_ui_t *ui, sp_str_t text, const ek_ui_badge_t *opts) {
  ek_ui_badge_t o = opts ? *opts : (ek_ui_badge_t){0};
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  bool neutral = o.tone == EK_UI_TONE_NEUTRAL;
  ek_color_t c = neutral ? t->text : ek_ui_tone_color(ui, o.tone);
  f32 fs = t->font_size * 0.86f;
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .padding = { 7, 7, 2, 2 }, .gap = 5, .radius = t->radius + 1.0f, .align_y = EK_UI_ALIGN_CENTER,
    .background = neutral ? t->background_pop : ek_ui_alpha(c, 0.16f), .kind = EK_UI_KIND_BADGE });
  if (o.dot) {
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(6), .height = EK_UI_FIXED(6), .radius = 3, .background = c });
    ek_ui_box_end(ui);
  }
  if (o.icon != EK_UI_ICON_NONE) {
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(fs), .height = EK_UI_FIXED(fs), .icon = o.icon, .icon_t = 1, .icon_color = c, .kind = EK_UI_KIND_ICON });
    ek_ui_box_end(ui);
  }
  ek_ui_text_box(ui, (sp_str_t){0}, text, &(ek_ui_text_style_t){ .size = fs, .color = c }, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
  ek_ui_box_end(ui);
}

void ek_ui_badge(ek_ui_t *ui, sp_str_t text, ek_ui_tone_t tone) {
  ek_ui_badge_pro(ui, text, &(ek_ui_badge_t){ .tone = tone });
}

ek_ui_signal_t ek_ui_chip(ek_ui_t *ui, sp_str_t label, bool *on) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  f32 h = ek_ui_row_h(ui);
  bool v = on && *on;
  ek_ui_box_t *b = ek_ui_box_begin(ui, label, &(ek_ui_box_desc_t){
    .height = EK_UI_FIXED(h), .padding = EK_UI_PAD_XY(h * 0.5f, 0), .gap = 6, .radius = h * 0.5f,
    .align_y = EK_UI_ALIGN_CENTER, .border_width = t->border_width,
    .flags = EK_UI_PRESSABLE | (v ? (u32)EK_UI_SELECTED : 0u), .kind = EK_UI_KIND_CHIP, .cursor = EK_CURSOR_HAND });
  ek_ui_signal_t s = ek_ui_signal(ui, b);
  if (s.clicked && on) {
    *on = v = !v;
    s.changed = true;
  }
  f32 a = ek_ui_animate(ui, b, v ? 1.0f : 0.0f);
  b->desc.background = ek_ui_alpha(t->background_pop, a);
  b->desc.border = ek_ui_mix(t->border, t->text_weak, a * 0.6f);
  if (a > 0.01f) {
    f32 is = t->font_size * a;
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(is), .height = EK_UI_FIXED(t->font_size), .icon = EK_UI_ICON_CHECK, .icon_t = a,
      .icon_color = t->text, .kind = EK_UI_KIND_ICON });
    ek_ui_box_end(ui);
  }
  ek_ui_text_box(ui, (sp_str_t){0}, ek_ui_display(label), NULL, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
  ek_ui_box_end(ui);
  return s;
}

// Up to two capitals: the first letters of the first and last words.
static u32 ek_ui_initials(sp_str_t name, c8 out[8]) {
  u32 n = 0, first = UINT32_MAX, last = UINT32_MAX;
  for (u32 i = 0; i < name.len; i++) {
    bool start = name.data[i] != ' ' && (i == 0 || name.data[i - 1u] == ' ');
    if (!start) continue;
    if (first == UINT32_MAX) first = i;
    else last = i;
  }
  u32 at[2] = { first, last };
  for (u32 k = 0; k < 2; k++) {
    if (at[k] == UINT32_MAX) continue;
    u32 i = at[k], len = 1;
    while (i + len < name.len && ((u8)name.data[i + len] & 0xC0u) == 0x80u) len++;
    if (n + len > 7u) break;
    for (u32 j = 0; j < len; j++) {
      c8 c = name.data[i + j];
      out[n++] = (c >= 'a' && c <= 'z') ? (c8)(c - 32) : c;
    }
  }
  return n;
}

void ek_ui_avatar(ek_ui_t *ui, sp_str_t name, f32 size, ek_ui_tone_t status) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  if (size <= 0.0f) size = ek_floorf(ek_ui_row_h(ui) * 1.35f);
  const ek_ui_tone_t tones[5] = { EK_UI_TONE_INFO, EK_UI_TONE_GOOD, EK_UI_TONE_VIOLET, EK_UI_TONE_WARN, EK_UI_TONE_BAD };
  ek_color_t c = ek_ui_tone_color(ui, tones[ek_ui_hash(0, name) % 5u]);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(size), .height = EK_UI_FIXED(size), .radius = size * 0.5f, .background = ek_ui_mix(t->background, c, 0.3f),
    .border = ek_ui_alpha(c, 0.35f), .border_width = 1, .align_x = EK_UI_ALIGN_CENTER, .align_y = EK_UI_ALIGN_CENTER,
    .kind = EK_UI_KIND_AVATAR });
  c8 ini[8];
  u32 n = ek_ui_initials(name, ini);
  ek_ui_text_box(ui, (sp_str_t){0}, (sp_str_t){ ini, n },
                 &(ek_ui_text_style_t){ .size = size * 0.38f, .color = ek_ui_mix(c, t->text, 0.45f) },
                 &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
  if (status != EK_UI_TONE_NEUTRAL) {
    f32 d = ek_floorf(size * 0.3f);
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(d), .height = EK_UI_FIXED(d), .radius = d * 0.5f, .background = ek_ui_tone_color(ui, status),
      .border = t->background, .border_width = 2,
      .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_RIGHT_BOTTOM, .to = EK_UI_RIGHT_BOTTOM, .offset = { 1, 1 } } });
    ek_ui_box_end(ui);
  }
  ek_ui_box_end(ui);
}

// ---------------------------------------------------------------------------
// The segmented control. Floating boxes draw over the flow, so the sliding
// selection carries the selected label itself: it covers the one under it,
// and while it moves the label moves with it.

ek_ui_signal_t ek_ui_segmented_pro(ek_ui_t *ui, sp_str_t key, const char *const *items, u32 count, u32 *selected,
                                   const ek_ui_segmented_t *opts) {
  ek_ui_segmented_t o = opts ? *opts : (ek_ui_segmented_t){0};
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  f32 h = ek_ui_row_h(ui);
  u32 sel = selected ? EK_MIN(*selected, count) : 0u;
  f32 icon = o.icon_size > 0.0f ? o.icon_size : t->font_size;
  f32 inset = 3.0f;
  ek_ui_box_t *c = ek_ui_box_begin(ui, key, &(ek_ui_box_desc_t){
    .width = o.fill ? EK_UI_GROW() : EK_UI_FIT(), .height = EK_UI_FIXED(h + inset * 2.0f), .padding = EK_UI_PAD(inset),
    .gap = 2, .radius = t->radius + inset, .background = t->field, .align_y = EK_UI_ALIGN_CENTER, .kind = EK_UI_KIND_SEGMENTED });
  ek_ui_signal_t result = { .box = c };
  if (!count) {
    ek_ui_box_end(ui);
    return result;
  }
  // Where the selection goes: last frame's place of the selected choice.
  u32 si = sel < count ? ek_ui_find(ui, ek_ui_key(ui, sp_cstr_as_str(items[sel]))) : 0u;
  ek_rect_t sr = si && ui->boxes[si].frames > 1 ? ui->boxes[si].rect : (ek_rect_t){0};
  for (u32 i = 0; i < count; i++) {
    sp_str_t label = sp_cstr_as_str(items[i]);
    ek_ui_box_t *b = ek_ui_box_begin(ui, label, &(ek_ui_box_desc_t){
      .width = o.fill ? EK_UI_GROW() : EK_UI_FIT(), .height = EK_UI_FIXED(h), .padding = EK_UI_PAD_XY(t->padding * 1.5f, 0),
      .gap = 6, .radius = t->radius, .align_x = EK_UI_ALIGN_CENTER, .align_y = EK_UI_ALIGN_CENTER,
      .flags = EK_UI_CLICKABLE | EK_UI_NAV, .kind = EK_UI_KIND_SEGMENT, .cursor = EK_CURSOR_HAND });
    ek_ui_signal_t s = ek_ui_signal(ui, b);
    if (s.clicked && i != sel) {
      sel = i;
      result.changed = true;
      if (selected) *selected = i;
    }
    if (s.clicked) result.clicked = true;
    if (o.focus && i == sel) ek_ui_set_focus(ui, b);
    ek_color_t fg = ek_ui_mix(t->text_weak, t->text, i == sel ? 1.0f : b->hot);
    if (o.icons) {
      ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
        .width = EK_UI_FIXED(icon), .height = EK_UI_FIXED(icon), .icon = o.icons[i], .icon_t = 1, .icon_color = fg,
        .kind = EK_UI_KIND_ICON });
      ek_ui_box_end(ui);
    }
    ek_ui_text_box(ui, (sp_str_t){0}, ek_ui_display(label), &(ek_ui_text_style_t){ .color = fg },
                   &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
    ek_ui_box_end(ui);
  }
  // The selection: eases to its choice (x and width, pixels from the control's left).
  if (sel == count) c->anim_at[1] = 0.0f;
  if (sr.width > 0.0f && c->frames > 1) {
    f32 tx = sr.x - c->rect.x, tw = sr.width;
    if (c->anim_at[1] <= 0.0f) {
      c->anim_at[0] = tx;
      c->anim_at[1] = tw;
    }
    c->anim_at[0] += (tx - c->anim_at[0]) * ui->rate_fast;
    c->anim_at[1] += (tw - c->anim_at[1]) * ui->rate_fast;
    if (ek_absf(tx - c->anim_at[0]) < 0.5f) c->anim_at[0] = tx;
    if (ek_absf(tw - c->anim_at[1]) < 0.5f) c->anim_at[1] = tw;
    f32 k = 1.0f / ui->in.scale;
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(c->anim_at[1] * k), .height = EK_UI_FIXED(h), .radius = t->radius, .gap = 6,
      .background = t->background_pop, .shadow = 2, .align_x = EK_UI_ALIGN_CENTER, .align_y = EK_UI_ALIGN_CENTER,
      .flags = EK_UI_NO_HIT, .kind = EK_UI_KIND_SEGMENT,
      .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_LEFT_TOP, .to = EK_UI_LEFT_TOP, .offset = { c->anim_at[0] * k, inset } } });
    if (o.icons) {
      ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
        .width = EK_UI_FIXED(icon), .height = EK_UI_FIXED(icon), .icon = o.icons[sel], .icon_t = 1,
        .icon_color = t->chosen_text, .kind = EK_UI_KIND_ICON });
      ek_ui_box_end(ui);
    }
    ek_ui_text_box(ui, (sp_str_t){0}, ek_ui_display(sp_cstr_as_str(items[sel])), &(ek_ui_text_style_t){ .color = t->chosen_text }, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
    ek_ui_box_end(ui);
  }
  ek_ui_box_end(ui);
  return result;
}

ek_ui_signal_t ek_ui_segmented(ek_ui_t *ui, sp_str_t key, const char *const *items, u32 count, u32 *selected) {
  return ek_ui_segmented_pro(ui, key, items, count, selected, NULL);
}

// ---------------------------------------------------------------------------
// Sidebar items, stepper, stars, alerts

ek_ui_signal_t ek_ui_nav_item(ek_ui_t *ui, sp_str_t label, ek_ui_icon_t icon, sp_str_t note, bool selected) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_box_t *row = ek_ui_box_begin(ui, label, &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .height = EK_UI_FIXED(ek_floorf(ek_ui_row_h(ui) * 1.3f)), .padding = EK_UI_PAD_XY(10, 0), .gap = 10,
    .radius = t->radius + 2.0f, .align_y = EK_UI_ALIGN_CENTER, .background = selected ? t->background_pop : (ek_color_t){0},
    .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_HOT_EFFECTS | (selected ? (u32)EK_UI_SELECTED : 0u), .kind = EK_UI_KIND_ROW,
    .cursor = EK_CURSOR_HAND });
  ek_ui_signal_t s = ek_ui_signal(ui, row);
  ek_color_t fg = selected ? t->text : ek_ui_mix(t->text_weak, t->text, row->hot);
  if (icon != EK_UI_ICON_NONE) {
    f32 is = ek_floorf(t->font_size * 1.15f);
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(is), .height = EK_UI_FIXED(is), .icon = icon, .icon_t = 1, .icon_color = fg, .kind = EK_UI_KIND_ICON });
    ek_ui_box_end(ui);
  }
  ek_ui_text_box(ui, (sp_str_t){0}, ek_ui_display(label), &(ek_ui_text_style_t){ .color = fg },
                 &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .flags = EK_UI_ELLIPSIS });
  if (note.len) {
    ek_ui_text_box(ui, (sp_str_t){0}, note, &(ek_ui_text_style_t){ .color = t->text_weak, .size = t->font_size * 0.9f },
                   &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
  }
  ek_ui_box_end(ui);
  return s;
}

// A small press target inside another control (the stepper's -/+, the calendar's arrows).
static ek_ui_signal_t ek_ui_ghost_button(ek_ui_t *ui, sp_str_t key, ek_ui_icon_t icon, f32 icon_t, f32 size, bool disabled) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_box_t *b = ek_ui_box_begin(ui, key, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(size), .height = EK_UI_FIXED(size), .radius = t->radius, .align_x = EK_UI_ALIGN_CENTER,
    .align_y = EK_UI_ALIGN_CENTER, .flags = EK_UI_CLICKABLE | EK_UI_HOT_EFFECTS | EK_UI_ACTIVE_EFFECTS | (disabled ? (u32)EK_UI_DISABLED : 0u),
    .kind = EK_UI_KIND_BUTTON, .cursor = EK_CURSOR_HAND });
  ek_ui_signal_t s = ek_ui_signal(ui, b);
  b->desc.background = ek_ui_alpha(t->button, b->hot);
  f32 is = ek_floorf(size * 0.55f);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(is), .height = EK_UI_FIXED(is), .icon = icon, .icon_t = icon_t, .icon_color = t->text, .kind = EK_UI_KIND_ICON });
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  return s;
}

ek_ui_signal_t ek_ui_stepper(ek_ui_t *ui, sp_str_t label, s32 *value, s32 min, s32 max) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  f32 h = ek_ui_row_h(ui);
  s32 v = value ? *value : 0, before = v;
  ek_ui_box_begin(ui, label, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .gap = t->gap, .align_y = EK_UI_ALIGN_CENTER });
  ek_ui_label_left(ui, ek_ui_display(label));
  ek_ui_box_t *f = ek_ui_box_begin(ui, sp_str_lit("##field"), &(ek_ui_box_desc_t){
    .height = EK_UI_FIXED(h), .radius = t->radius, .background = t->field, .border = t->border, .border_width = t->border_width,
    .align_y = EK_UI_ALIGN_CENTER, .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_NAV_KEEPS_X, .kind = EK_UI_KIND_FIELD });
  ek_ui_signal_t s = ek_ui_signal(ui, f);
  u32 nav = ek_ui_nav_keys(ui, f);
  if (ek_ui_ghost_button(ui, sp_str_lit("##minus"), EK_UI_ICON_MINUS, 1, h, v <= min).clicked || (nav & EK_UI_NAV_LEFT)) v--;
  c8 buf[24];
  sp_str_r num = sp_fmt_buf(buf, sizeof(buf), "{}", sp_fmt_int(v));
  ek_ui_text_box(ui, (sp_str_t){0}, num.err ? (sp_str_t){0} : num.value, &(ek_ui_text_style_t){ .align = EK_ALIGN_CENTER },
                 &(ek_ui_box_desc_t){ .width = EK_UI_FIT(.min = 36), .flags = EK_UI_NO_WRAP });
  if (ek_ui_ghost_button(ui, sp_str_lit("##plus"), EK_UI_ICON_PLUS, 1, h, v >= max).clicked || (nav & EK_UI_NAV_RIGHT)) v++;
  if (min < max) v = EK_CLAMP(v, min, max);
  if (v != before) {
    s.changed = true;
    if (value) *value = v;
  }
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  return s;
}

ek_ui_signal_t ek_ui_rating(ek_ui_t *ui, sp_str_t key, u32 *value, u32 max) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  f32 size = ek_floorf(ek_ui_row_h(ui) * 0.85f), gap = 2.0f;
  u32 v = value ? EK_MIN(*value, max) : 0u;
  ek_ui_box_t *b = ek_ui_box_begin(ui, key, &(ek_ui_box_desc_t){
    .gap = gap, .align_y = EK_UI_ALIGN_CENTER, .radius = t->radius,
    .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_NAV_KEEPS_X, .kind = EK_UI_KIND_BOX, .cursor = EK_CURSOR_HAND });
  ek_ui_signal_t s = ek_ui_signal(ui, b);
  u32 hover = 0;
  if (s.hovered && !ui->nav_activate) hover = EK_MIN((u32)(s.mouse.x / ((size + gap) * ui->in.scale)) + 1u, max);
  u32 nav = ek_ui_nav_keys(ui, b);
  u32 nv = v;
  if (s.clicked && hover) nv = hover == v ? 0u : hover;
  if ((nav & EK_UI_NAV_LEFT) && nv > 0) nv--;
  if ((nav & EK_UI_NAV_RIGHT) && nv < max) nv++;
  if (nv != v) {
    v = nv;
    s.changed = true;
    if (value) *value = v;
  }
  u32 shown = hover ? hover : v;
  ek_color_t on = t->text_warn;
  for (u32 i = 0; i < max; i++) {
    bool lit = i < shown;
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(size), .height = EK_UI_FIXED(size), .icon = EK_UI_ICON_STAR, .icon_t = lit ? 1.0f : 0.0f,
      .icon_color = lit ? (hover && i >= v ? ek_ui_alpha(on, 0.6f) : on) : t->text_weak, .kind = EK_UI_KIND_ICON });
    ek_ui_box_end(ui);
  }
  ek_ui_box_end(ui);
  return s;
}

void ek_ui_alert(ek_ui_t *ui, ek_ui_tone_t tone, sp_str_t title, sp_str_t text) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_color_t c = ek_ui_tone_color(ui, tone);
  ek_ui_icon_t icon = tone == EK_UI_TONE_GOOD ? EK_UI_ICON_CHECK_CIRCLE
                    : (tone == EK_UI_TONE_WARN || tone == EK_UI_TONE_BAD) ? EK_UI_ICON_WARNING : EK_UI_ICON_INFO;
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .padding = EK_UI_PAD(12), .gap = 10, .radius = t->window_radius, .background = ek_ui_alpha(c, 0.1f),
    .border = ek_ui_alpha(c, 0.35f), .border_width = 1, .kind = EK_UI_KIND_ALERT });
  f32 is = ek_floorf(t->font_size * 1.2f);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(is), .height = EK_UI_FIXED(is), .icon = icon, .icon_t = 1, .icon_color = c, .kind = EK_UI_KIND_ICON });
  ek_ui_box_end(ui);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .direction = EK_UI_COLUMN, .gap = 3 });
  if (title.len) ek_ui_label_pro(ui, title, &(ek_ui_label_t){ .bold = true, .width = EK_UI_GROW() });
  if (text.len) ek_ui_label_pro(ui, text, &(ek_ui_label_t){ .weak = true, .width = EK_UI_GROW() });
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
}

// ---------------------------------------------------------------------------
// The calendar: weeks start on Monday.

static bool ek_ui_leap_year(s32 y) {
  return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

static u32 ek_ui_month_days(s32 y, u32 m) {
  const u8 days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
  if (m < 1 || m > 12) return 30;
  return m == 2 && ek_ui_leap_year(y) ? 29u : days[m - 1u];
}

// 0 Sunday .. 6 Saturday (Sakamoto's method).
static u32 ek_ui_weekday(s32 y, u32 m, u32 d) {
  const s32 k[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
  if (m < 1 || m > 12) return 0;
  if (m < 3) y--;
  s32 w = (y + y / 4 - y / 100 + y / 400 + k[m - 1u] + (s32)d) % 7;
  return (u32)(w < 0 ? w + 7 : w);
}

static void ek_ui_month_step(s32 *y, u32 *m, s32 by) {
  s32 i = *y * 12 + (s32)*m - 1 + by;
  *y = i >= 0 ? i / 12 : (i - 11) / 12;
  *m = (u32)(i - *y * 12) + 1u;
}

bool ek_ui_calendar(ek_ui_t *ui, sp_str_t key, ek_date_t *date, ek_date_t today) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  f32 cell = ek_floorf(ek_ui_row_h(ui) * 1.1f);
  ek_ui_box_t *c = ek_ui_box_begin(ui, key, &(ek_ui_box_desc_t){ .direction = EK_UI_COLUMN, .gap = 4 });
  // The month shown: kept in the box, first from the date (or today).
  if (!c->value) {
    ek_date_t from = date && date->year ? *date : today;
    if (!from.year) from = (ek_date_t){ .year = 2026, .month = 1, .day = 1 };
    c->value = (u64)((s64)from.year * 12 + (s64)from.month - 1) + 1u;
  }
  s64 mi = (s64)c->value - 1;
  s32 year = (s32)(mi / 12);
  u32 month = (u32)(mi % 12) + 1u;
  const char *const names[12] = { "January", "February", "March", "April", "May", "June", "July", "August",
                                   "September", "October", "November", "December" };
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .align_y = EK_UI_ALIGN_CENTER, .padding = { 4, 0, 0, 4 } });
  c8 title[48];
  sp_str_r tr = sp_fmt_buf(title, sizeof(title), "{} {}", sp_fmt_cstr(names[month - 1u]), sp_fmt_int(year));
  ek_ui_label_pro(ui, tr.err ? (sp_str_t){0} : tr.value, &(ek_ui_label_t){ .bold = true, .width = EK_UI_GROW(), .no_wrap = true });
  s32 step = 0;
  if (ek_ui_ghost_button(ui, sp_str_lit("##prev"), EK_UI_ICON_CHEVRON, 2.0f, cell * 0.8f, false).clicked) step = -1;
  if (ek_ui_ghost_button(ui, sp_str_lit("##next"), EK_UI_ICON_CHEVRON, 0.0f, cell * 0.8f, false).clicked) step = 1;
  ek_ui_box_end(ui);
  const char *const heads[7] = { "Mo", "Tu", "We", "Th", "Fr", "Sa", "Su" };
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .gap = 2 });
  for (u32 i = 0; i < 7; i++) {
    ek_ui_text_box(ui, (sp_str_t){0}, sp_cstr_as_str(heads[i]),
                   &(ek_ui_text_style_t){ .color = t->text_weak, .size = t->font_size * 0.9f, .align = EK_ALIGN_CENTER },
                   &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(cell), .flags = EK_UI_NO_WRAP });
  }
  ek_ui_box_end(ui);
  // Six weeks from the Monday on or before the first.
  s32 y = year;
  u32 m = month, lead = (ek_ui_weekday(year, month, 1) + 6u) % 7u, d;
  if (lead) {
    ek_ui_month_step(&y, &m, -1);
    d = ek_ui_month_days(y, m) - lead + 1u;
  } else {
    d = 1;
  }
  bool picked = false;
  for (u32 w = 0; w < 6; w++) {
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .gap = 2 });
    for (u32 i = 0; i < 7; i++) {
      bool inside = m == month;
      bool sel = date && date->year == y && date->month == m && date->day == d;
      bool now = today.year == y && today.month == m && today.day == d;
      c8 name[16];
      sp_str_r nr = sp_fmt_buf(name, sizeof(name), "##d{}", sp_fmt_uint(w * 7u + i));
      ek_ui_box_t *b = ek_ui_box_begin(ui, nr.err ? (sp_str_t){0} : nr.value, &(ek_ui_box_desc_t){
        .width = EK_UI_FIXED(cell), .height = EK_UI_FIXED(cell), .radius = cell * 0.5f, .align_x = EK_UI_ALIGN_CENTER,
        .align_y = EK_UI_ALIGN_CENTER, .background = sel ? t->text : (ek_color_t){0},
        .border = now && !sel ? t->text_weak : (ek_color_t){0}, .border_width = 1.5f,
        .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_HOT_EFFECTS | (sel ? (u32)EK_UI_SELECTED : 0u), .kind = EK_UI_KIND_DAY,
        .cursor = EK_CURSOR_HAND });
      ek_ui_signal_t s = ek_ui_signal(ui, b);
      if (!sel) b->desc.background = ek_ui_alpha(t->button, b->hot);
      if (s.clicked && date) {
        *date = (ek_date_t){ .year = y, .month = m, .day = d, .weekday = ek_ui_weekday(y, m, d) };
        picked = true;
        if (!inside) c->value = (u64)((s64)y * 12 + (s64)m - 1) + 1u;
      }
      c8 num[8];
      sp_str_r dr = sp_fmt_buf(num, sizeof(num), "{}", sp_fmt_uint(d));
      ek_color_t fg = sel ? t->background : (inside ? t->text : ek_ui_alpha(t->text_weak, 0.6f));
      ek_ui_text_box(ui, (sp_str_t){0}, dr.err ? (sp_str_t){0} : dr.value, &(ek_ui_text_style_t){ .color = fg },
                     &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
      ek_ui_box_end(ui);
      if (++d > ek_ui_month_days(y, m)) {
        d = 1;
        ek_ui_month_step(&y, &m, 1);
      }
    }
    ek_ui_box_end(ui);
  }
  if (step) {
    s32 sy = year;
    u32 sm = month;
    ek_ui_month_step(&sy, &sm, step);
    c->value = (u64)((s64)sy * 12 + (s64)sm - 1) + 1u;
  }
  ek_ui_box_end(ui);
  return picked;
}

// ---------------------------------------------------------------------------
// Toasts: kept in the UI, built at ek_ui_frame_end over everything.

void ek_ui_toast(ek_ui_t *ui, sp_str_t text, ek_ui_tone_t tone) {
  if (ui->toast_count == EK_UI_TOASTS) { // the oldest goes
    for (u32 i = 1; i < EK_UI_TOASTS; i++) ui->toasts[i - 1u] = ui->toasts[i];
    ui->toast_count--;
  }
  ek_ui_toast_t *to = &ui->toasts[ui->toast_count++];
  u32 n = EK_MIN(text.len, (u32)sizeof(to->text));
  while (n > 0 && n < text.len && ((u8)text.data[n] & 0xC0u) == 0x80u) n--; // whole characters
  EK_MEM_COPY(to->text, text.data, n);
  to->len = n;
  to->tone = tone;
  to->age = 0.0f;
  to->id = ++ui->toast_next;
}

static void ek_ui_toasts_build(ek_ui_t *ui) {
  // Age them (not while the mouse is on one), and drop the old.
  u32 kept = 0;
  for (u32 i = 0; i < ui->toast_count; i++) {
    ek_ui_toast_t *to = &ui->toasts[i];
    u32 b = ek_ui_find(ui, ek_ui_key_mix((ek_ui_key_t){ to->id * 0x9e3779b97f4a7c15ull + 1u }, "##toast"));
    bool held = b && ui->boxes[b].hot > 0.5f && to->age < EK_UI_TOAST_LIFE;
    if (!held) to->age += ui->in.dt;
    if (to->age < EK_UI_TOAST_LIFE + EK_UI_TOAST_FADE) ui->toasts[kept++] = *to;
  }
  ui->toast_count = kept;
  if (!kept) return;
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_box_begin_key(ui, ek_ui_key_global(sp_str_lit("##ek_toasts")), sp_str_lit("##toasts"), &(ek_ui_box_desc_t){
    .direction = EK_UI_COLUMN, .gap = 8, .align_x = EK_UI_ALIGN_END,
    .floating = { .kind = EK_UI_FLOAT_SCREEN, .self = EK_UI_RIGHT_BOTTOM, .to = EK_UI_RIGHT_BOTTOM, .offset = { -16, -16 },
                  .z = EK_UI_TIP_Z - 1 } });
  for (u32 i = 0; i < ui->toast_count; i++) {
    ek_ui_toast_t *to = &ui->toasts[i];
    f32 a = EK_CLAMP((EK_UI_TOAST_LIFE + EK_UI_TOAST_FADE - to->age) / EK_UI_TOAST_FADE, 0.0f, 1.0f);
    ek_color_t c = to->tone == EK_UI_TONE_NEUTRAL ? t->text : ek_ui_tone_color(ui, to->tone);
    ek_ui_box_t *b = ek_ui_box_begin_key(ui, ek_ui_key_mix((ek_ui_key_t){ to->id * 0x9e3779b97f4a7c15ull + 1u }, "##toast"),
                                         sp_str_lit("##toast"), &(ek_ui_box_desc_t){
      .width = EK_UI_FIT(.min = 240, .max = 380), .padding = EK_UI_PAD_XY(14, 11), .gap = 10, .align_y = EK_UI_ALIGN_CENTER,
      .radius = t->window_radius, .background = ek_ui_alpha(t->floating_background, a), .blur = a > 0.9f ? t->blur : 0.0f,
      .border = ek_ui_alpha(t->floating_border, a), .border_width = 1, .shadow = t->shadow_size,
      .shadow_color = ek_ui_alpha(t->shadow, a), .flags = EK_UI_CLICKABLE | EK_UI_POP_IN | EK_UI_ANIMATE_Y,
      .kind = EK_UI_KIND_TOAST, .cursor = EK_CURSOR_HAND });
    if (ek_ui_signal(ui, b).clicked) to->age = EK_UI_TOAST_LIFE; // fades out now
    ek_ui_icon_t icon = to->tone == EK_UI_TONE_GOOD ? EK_UI_ICON_CHECK_CIRCLE
                      : (to->tone == EK_UI_TONE_WARN || to->tone == EK_UI_TONE_BAD) ? EK_UI_ICON_WARNING : EK_UI_ICON_INFO;
    f32 is = ek_floorf(t->font_size * 1.15f);
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(is), .height = EK_UI_FIXED(is), .icon = icon, .icon_t = 1, .icon_color = ek_ui_alpha(c, a),
      .kind = EK_UI_KIND_ICON });
    ek_ui_box_end(ui);
    ek_ui_text_box(ui, (sp_str_t){0}, (sp_str_t){ to->text, to->len }, &(ek_ui_text_style_t){ .color = ek_ui_alpha(t->text, a) },
                   &(ek_ui_box_desc_t){ .width = EK_UI_GROW() });
    ek_ui_box_end(ui);
  }
  ek_ui_box_end(ui);
}

// ---------------------------------------------------------------------------
// The command palette

// How well query matches text: -1 when its letters (case folded, spaces
// skipped) don't all appear in order; else more for letters at word starts,
// in runs, and near the start, less for long texts.
static s32 ek_ui_fuzzy(sp_str_t q, sp_str_t s) {
  s32 score = 0;
  u32 qi = 0;
  bool run = false;
  for (u32 i = 0; i < s.len; i++) {
    while (qi < q.len && q.data[qi] == ' ') qi++;
    if (qi == q.len) break;
    c8 a = s.data[i], b = q.data[qi];
    a = (a >= 'A' && a <= 'Z') ? (c8)(a + 32) : a;
    b = (b >= 'A' && b <= 'Z') ? (c8)(b + 32) : b;
    if (a != b) {
      run = false;
      continue;
    }
    c8 prev = i ? s.data[i - 1u] : ' ';
    bool word = prev == ' ' || prev == '-' || prev == '_' || prev == '/' || prev == '.' ||
                (s.data[i] >= 'A' && s.data[i] <= 'Z' && prev >= 'a' && prev <= 'z');
    score += 1 + (word ? 8 : 0) + (run ? 5 : 0) + (i < 4u ? 4 - (s32)i : 0);
    run = true;
    qi++;
  }
  while (qi < q.len && q.data[qi] == ' ') qi++;
  if (qi < q.len) return -1;
  score -= (s32)(s.len / 8u);
  return EK_MAX(score, 0);
}

void ek_ui_palette_open(ek_ui_t *ui, sp_str_t key) {
  f32 k = ui->in.scale > 0.0f ? ui->in.scale : 1.0f;
  f32 w = EK_MIN(560.0f, ui->in.size.x / k - 32.0f);
  ek_rect_t at = { (ui->in.size.x - w * k) * 0.5f, ui->in.size.y * 0.14f, 0.0f, 0.0f };
  ek_ui_popup_open(ui, key, &(ek_ui_popup_t){ .anchor = at, .modal = true, .width = w });
  ui->palette_query[0] = 0;
  ui->palette_sel = 0;
  ui->palette_fresh = true;
}

s32 ek_ui_palette(ek_ui_t *ui, sp_str_t key, const ek_ui_command_t *items, u32 count) {
  ek_ui_key_t pk = ek_ui_key_global(key);
  s32 open = ek_ui_popup_index(ui, pk);
  if (open < 0 || !ek_ui_popup_begin_key(ui, pk, 6.0f)) return -1;
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  // Up, down and Enter are the list's, not the field's.
  u32 keys = ui->in.keys;
  ui->in.keys &= ~(u32)(EK_UI_KEY_UP | EK_UI_KEY_DOWN | EK_UI_KEY_ENTER | EK_UI_KEY_PAGE_UP | EK_UI_KEY_PAGE_DOWN);
  sp_str_t label = sp_str_lit("Type a command or search##ek_palette");
  ek_ui_key_t fk = ek_ui_key(ui, label);
  // Escape leaves the field and closes the palette at once.
  bool cancel = ui->cancel_used && ui->nav.v == fk.v;
  if (ui->palette_fresh) {
    ui->focus = fk;
    ui->caret = ui->anchor = 0;
    ui->caret_reset = true;
    ui->palette_fresh = false;
  }
  ek_ui_signal_t fs = ek_ui_edit_widget(ui, label, ui->palette_query, (u32)sizeof(ui->palette_query), false, 0.0f);
  ui->in.keys = keys;
  sp_str_t q = sp_cstr_as_str(ui->palette_query);
  // The matches, best first (stable: the program's order on ties).
  ek_temp_t scratch = ek_scratch_begin(ui->frame);
  u32 *order = EK_PUSH_ARRAY(scratch.arena, u32, count + 1u);
  s32 *score = EK_PUSH_ARRAY(scratch.arena, s32, count + 1u);
  u32 n = 0;
  for (u32 i = 0; i < count; i++) {
    s32 sc = ek_ui_fuzzy(q, sp_cstr_as_str(items[i].name));
    if (sc < 0) continue;
    u32 j = n++;
    while (j > 0 && score[j - 1u] < sc) {
      order[j] = order[j - 1u];
      score[j] = score[j - 1u];
      j--;
    }
    order[j] = i;
    score[j] = sc;
  }
  if (fs.changed) ui->palette_sel = 0;
  bool moved = false;
  if (n && (keys & EK_UI_KEY_UP)) ui->palette_sel = ui->palette_sel ? ui->palette_sel - 1u : n - 1u, moved = true;
  if (n && (keys & EK_UI_KEY_DOWN)) ui->palette_sel = (ui->palette_sel + 1u) % n, moved = true;
  if (ui->palette_sel >= n) ui->palette_sel = n ? n - 1u : 0u;
  s32 chosen = -1;
  f32 h = ek_floorf(ek_ui_row_h(ui) * 1.3f);
  ek_ui_box_t *list = ek_ui_scroll_begin(ui, sp_str_lit("##ek_palette_list"), &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .height = EK_UI_FIT(.max = h * 8.0f + 8.0f), .direction = EK_UI_COLUMN, .padding = { 0, 0, 4, 0 },
    .gap = 1, .scroll_y = true });
  for (u32 k = 0; k < n; k++) {
    const ek_ui_command_t *it = &items[order[k]];
    bool sel = k == ui->palette_sel;
    c8 name[24];
    sp_str_r nr = sp_fmt_buf(name, sizeof(name), "##c{}", sp_fmt_uint(order[k]));
    ek_ui_box_t *row = ek_ui_box_begin(ui, nr.err ? (sp_str_t){0} : nr.value, &(ek_ui_box_desc_t){
      .width = EK_UI_GROW(), .height = EK_UI_FIXED(h), .padding = EK_UI_PAD_XY(10, 0), .gap = 10, .radius = t->radius,
      .align_y = EK_UI_ALIGN_CENTER, .background = sel ? t->background_pop : (ek_color_t){0},
      .flags = EK_UI_CLICKABLE | (sel ? (u32)EK_UI_SELECTED : 0u), .kind = EK_UI_KIND_ROW, .cursor = EK_CURSOR_HAND });
    ek_ui_signal_t s = ek_ui_signal(ui, row);
    if (s.hovered && ui->in.mouse_moved) ui->palette_sel = k;
    if (s.clicked) chosen = (s32)order[k];
    if (sel && moved && list->rect.height > 0.0f) { // keep it in view
      f32 top = row->rect.y - list->rect.y + list->scroll.y, bottom = top + row->rect.height;
      f32 view = list->rect.height;
      if (top < list->scroll_target.y) list->scroll_target.y = top;
      if (bottom > list->scroll_target.y + view) list->scroll_target.y = bottom - view;
    }
    if (it->icon != EK_UI_ICON_NONE) {
      f32 is = ek_floorf(t->font_size * 1.1f);
      ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
        .width = EK_UI_FIXED(is), .height = EK_UI_FIXED(is), .icon = it->icon, .icon_t = 1,
        .icon_color = sel ? t->text : t->text_weak, .kind = EK_UI_KIND_ICON });
      ek_ui_box_end(ui);
    }
    ek_ui_text_box(ui, (sp_str_t){0}, sp_cstr_as_str(it->name), NULL, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .flags = EK_UI_ELLIPSIS });
    if (it->hint) {
      ek_ui_text_box(ui, (sp_str_t){0}, sp_cstr_as_str(it->hint), &(ek_ui_text_style_t){ .color = t->text_weak, .size = t->font_size * 0.9f },
                     &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
    }
    ek_ui_box_end(ui);
  }
  if (!n) {
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .padding = EK_UI_PAD(12), .align_x = EK_UI_ALIGN_CENTER });
    ek_ui_label_pro(ui, sp_str_lit("No matches"), &(ek_ui_label_t){ .weak = true });
    ek_ui_box_end(ui);
  }
  ek_ui_scroll_end(ui);
  if (n && (keys & EK_UI_KEY_ENTER)) chosen = (s32)order[ui->palette_sel];
  ek_temp_end(scratch);
  ek_ui_popup_end(ui);
  if (chosen >= 0 || cancel) {
    s32 i = ek_ui_popup_index(ui, pk);
    if (i >= 0) ek_ui_popup_close_from(ui, (u32)i);
    if (ui->focus.v == fk.v) ui->focus = (ek_ui_key_t){0};
    if (ui->nav.v == fk.v) ui->nav_visible = false;
  }
  return chosen;
}
