// The on-screen keyboard (ek_ui.h): built at the end of the frame, over
// everything, while a text field it types into is being edited. What it types
// becomes the next frame's typed text and keys (ek_ui_frame_begin), so the
// field edits exactly as with a real keyboard, undo included. Pure.

void ek_ui_set_keyboard(ek_ui_t *ui, ek_ui_keyboard_mode_t mode) {
  ui->osk_mode = mode;
  if (mode == EK_UI_KEYBOARD_NEVER) ui->osk_open = false;
}

bool ek_ui_keyboard_open(ek_ui_t *ui) {
  return ui->osk_open;
}

static const char *const ek_ui_keyboard_letters[3] = { "qwertyuiop", "asdfghjkl'", "zxcvbnm,.-" };
static const char *const ek_ui_keyboard_symbols[3] = { "!@#$%^&*()", "_+=/\\:;\"<>", "[]{}|~`?" };

static ek_ui_key_t ek_ui_keyboard_key(const char *name) {
  return ek_ui_key_mix(ek_ui_key_global(sp_str_lit("##ek_keyboard")), name);
}

// Called by text fields when editing starts: by a gamepad, or always.
static void ek_ui_keyboard_start(ek_ui_t *ui, ek_ui_key_t field, bool by_gamepad) {
  if (ui->osk_mode == EK_UI_KEYBOARD_NEVER || (ui->osk_mode == EK_UI_KEYBOARD_GAMEPAD && !by_gamepad)) return;
  if (ui->osk_open && ui->osk_field.v == field.v) return;
  ui->osk_open = true;
  ui->osk_field = field;
  ui->osk_shift = ui->osk_symbols = false;
  ui->nav = ek_ui_keyboard_key("##k_q");
  ui->nav_visible = by_gamepad;
  ui->osk_fresh = true; // the press that started the field must not also type the first key
}

static void ek_ui_keyboard_type(ek_ui_t *ui, sp_str_t s) {
  if (ui->osk_len + s.len <= sizeof(ui->osk_text)) {
    EK_MEM_COPY(ui->osk_text + ui->osk_len, s.data, s.len);
    ui->osk_len += s.len;
  }
}

// Its measure, 1 where there is room: keys get smaller so that it is no wider than the screen, nor higher than half of it.
static f32 ek_ui_keyboard_fit(ek_ui_t *ui) {
  f32 wide = ui->in.size.x / ui->in.scale - 28.0f, high = ui->in.size.y / ui->in.scale * 0.5f - 36.0f;
  return EK_CLAMP(EK_MIN(wide / 642.0f, high / 234.0f), 0.45f, 1.0f); // thirteen and a third keys, five rows
}

// A key: its label, what it types (or keys it sends), its width in key units.
static bool ek_ui_keyboard_button(ek_ui_t *ui, const char *name, sp_str_t label, f32 units, bool lit) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  f32 fit = ek_ui_keyboard_fit(ui);
  ek_ui_box_t *b = ek_ui_box_begin_key(ui, ek_ui_keyboard_key(name), label, &(ek_ui_box_desc_t){
    .width = units > 0.0f ? EK_UI_FIXED((42.0f * units + 6.0f * (units - 1.0f)) * fit) : EK_UI_GROW(),
    .height = EK_UI_FIXED(42.0f * fit),
    .radius = t->radius * 1.5f, .background = lit ? ek_ui_alpha(t->accent, 0.45f) : t->button, .border = t->border,
    .border_width = 1, .align_x = EK_UI_ALIGN_CENTER, .align_y = EK_UI_ALIGN_CENTER,
    .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_HOT_EFFECTS | EK_UI_ACTIVE_EFFECTS | EK_UI_KEEPS_FOCUS,
    .kind = EK_UI_KIND_KEY });
  bool clicked = ek_ui_signal(ui, b).clicked && !ui->osk_fresh;
  ek_ui_text_box(ui, (sp_str_t){0}, label, NULL, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
  ek_ui_box_end(ui);
  return clicked;
}

static void ek_ui_keyboard_build(ek_ui_t *ui) {
  if (!ui->osk_open) return;
  u32 f = ek_ui_find(ui, ui->osk_field);
  if (ui->focus.v != ui->osk_field.v || !f || ui->boxes[f].last_frame != ui->frame_index) {
    ui->osk_open = false; // the field stopped editing (Enter, a click elsewhere) or went away
    return;
  }
  // The pad's shortcuts.
  if (ui->in.nav & EK_UI_NAV_MENU) ui->osk_keys |= EK_UI_KEY_BACKSPACE;
  if (ui->in.nav & EK_UI_NAV_TAB_PREV) ui->osk_keys |= EK_UI_KEY_LEFT;
  if (ui->in.nav & EK_UI_NAV_TAB_NEXT) ui->osk_keys |= EK_UI_KEY_RIGHT;
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  u32 panel = ek_ui_find(ui, ek_ui_keyboard_key("##panel"));
  f32 fit = ek_ui_keyboard_fit(ui), takes = (panel ? ui->boxes[panel].rect.height : 0.0f) + 24.0f * ui->in.scale;
  ek_rect_t writes = ui->boxes[f].rect; // where it would hide less of what is written
  bool over = writes.y + writes.height - (ui->in.size.y - takes) > EK_MAX(takes - writes.y, 0.0f);
  ek_ui_parent_push(ui, ek_ui_at(ui, ui->root));
  ek_ui_box_begin_key(ui, ek_ui_keyboard_key("##panel"), sp_str_lit("##keyboard"), &(ek_ui_box_desc_t){
    .direction = EK_UI_COLUMN, .padding = EK_UI_PAD(10), .gap = 6 * fit, .align_x = EK_UI_ALIGN_CENTER,
    .background = t->floating_background, .blur = t->blur, .border = t->floating_border, .border_width = 1, .radius = t->window_radius,
    .shadow = t->shadow_size, .flags = EK_UI_NAV_GROUP | EK_UI_POP_IN | EK_UI_KEEPS_FOCUS | EK_UI_OPAQUE,
    .kind = EK_UI_KIND_KEYBOARD,
    .floating = { .kind = EK_UI_FLOAT_SCREEN, .self = over ? EK_UI_CENTER_TOP : EK_UI_CENTER_BOTTOM,
                  .to = over ? EK_UI_CENTER_TOP : EK_UI_CENTER_BOTTOM, .offset = { 0, over ? 16 : -16 },
                  .z = EK_UI_TIP_Z - 16 } });
  const char *const *rows = ui->osk_symbols ? ek_ui_keyboard_symbols : ek_ui_keyboard_letters;
  for (u32 r = 0; r < 4; r++) {
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .gap = 6 * fit, .width = r == 3 ? EK_UI_GROW() : EK_UI_FIT() });
    const char *row = r == 0 ? "1234567890" : rows[r - 1u];
    if (r == 3 && !ui->osk_symbols) {
      if (ek_ui_keyboard_button(ui, "##k_shift", sp_str_lit("Shift"), 1.5f, ui->osk_shift)) ui->osk_shift = !ui->osk_shift;
    }
    for (u32 i = 0; row[i]; i++) {
      c8 ch = row[i];
      if (ui->osk_shift && ch >= 'a' && ch <= 'z') ch = (c8)(ch - 'a' + 'A');
      c8 name[8] = { '#', '#', 'k', '_', row[i], 0 };
      if (ek_ui_keyboard_button(ui, name, (sp_str_t){ &ch, 1 }, 1.0f, false)) {
        ek_ui_keyboard_type(ui, (sp_str_t){ &ch, 1 });
        ui->osk_shift = false; // one capital
      }
    }
    if (r == 3) {
      if (ek_ui_keyboard_button(ui, "##k_back", sp_str_lit("Del"), 1.5f, false)) ui->osk_keys |= EK_UI_KEY_BACKSPACE;
    }
    ek_ui_box_end(ui);
  }
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .gap = 6 * fit, .width = EK_UI_GROW() });
  if (ek_ui_keyboard_button(ui, "##k_page", ui->osk_symbols ? sp_str_lit("abc") : sp_str_lit("?#&"), 1.5f, false)) {
    ui->osk_symbols = !ui->osk_symbols;
  }
  if (ek_ui_keyboard_button(ui, "##k_left", sp_str_lit("<"), 1.0f, false)) ui->osk_keys |= EK_UI_KEY_LEFT;
  if (ek_ui_keyboard_button(ui, "##k_space", sp_str_lit("Space"), 0.0f, false)) ek_ui_keyboard_type(ui, sp_str_lit(" "));
  if (ek_ui_keyboard_button(ui, "##k_right", sp_str_lit(">"), 1.0f, false)) ui->osk_keys |= EK_UI_KEY_RIGHT;
  if (ek_ui_keyboard_button(ui, "##k_done", sp_str_lit("Done"), 2.0f, true)) {
    ui->osk_open = false;
    ui->nav = ui->osk_field;
    ui->focus = (ek_ui_key_t){0};
  }
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  ek_ui_parent_pop(ui);
  ui->osk_fresh = false;
}
