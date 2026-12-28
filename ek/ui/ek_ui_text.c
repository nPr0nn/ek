// Text fields and areas (ek_ui.h): one editor for both. The caret and the
// selection are byte offsets kept in the UI (one field has the keyboard at a
// time); where they show comes from the host's text metrics (caret position
// and hit test at the text's wrap width), so wrapped lines, kerning and
// fallback fonts all agree with what is drawn. An undo history of whole
// states (typing coalesces) is kept for the field being edited. Pure, like
// the core. Unity fragment after ek_ui_widgets.c.

static u32 ek_ui_utf8_prev(const c8 *s, u32 i) {
  while (i > 0) {
    i--;
    if (((u8)s[i] & 0xC0u) != 0x80u) break;
  }
  return i;
}

static u32 ek_ui_utf8_next(const c8 *s, u32 len, u32 i) {
  if (i >= len) return len;
  i++;
  while (i < len && ((u8)s[i] & 0xC0u) == 0x80u) i++;
  return i;
}

static bool ek_ui_word_char(c8 c) {
  u8 u = (u8)c;
  return (u >= '0' && u <= '9') || (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || u == '_' || u >= 0x80u;
}

// Word moves: past spaces, then past the word (or past one run of punctuation).
static u32 ek_ui_word_left(const c8 *s, u32 i) {
  while (i > 0 && (s[i - 1u] == ' ' || s[i - 1u] == '\n')) i--;
  bool word = i > 0 && ek_ui_word_char(s[i - 1u]);
  while (i > 0 && s[i - 1u] != ' ' && s[i - 1u] != '\n' && ek_ui_word_char(s[i - 1u]) == word) i--;
  return i;
}

static u32 ek_ui_word_right(const c8 *s, u32 len, u32 i) {
  bool word = i < len && ek_ui_word_char(s[i]);
  while (i < len && s[i] != ' ' && s[i] != '\n' && ek_ui_word_char(s[i]) == word) i++;
  while (i < len && (s[i] == ' ' || s[i] == '\n')) i++;
  return i;
}

static void ek_ui_text_replace(c8 *buf, u32 cap, u32 *len, u32 a, u32 b, sp_str_t with) {
  // [a, b) becomes with, as much as fits (whole characters).
  u32 room = cap - 1u - (*len - (b - a));
  u32 n = EK_MIN(with.len, room);
  while (n > 0 && n < with.len && ((u8)with.data[n] & 0xC0u) == 0x80u) n--;
  EK_MEM_MOVE(buf + a + n, buf + b, *len - b);
  EK_MEM_COPY(buf + a, with.data, n);
  *len = *len - (b - a) + n;
  buf[*len] = 0;
}

// ---------------------------------------------------------------------------
// Undo: states[i] is the text after edit i; pos is the one shown.

static u32 ek_ui_undo_end(ek_ui_t *ui) {
  if (!ui->undo_count) return 0;
  u32 last = ui->undo_count - 1u;
  u32 len;
  EK_MEM_COPY(&len, ui->undo + ui->undo_offsets[last], 4);
  return ui->undo_offsets[last] + 4u + len;
}

static void ek_ui_undo_store(ek_ui_t *ui, const c8 *buf, u32 len, u32 caret) {
  // Full (states or bytes): the oldest goes.
  while (ui->undo_count && (ui->undo_count == 64u || ek_ui_undo_end(ui) + 4u + len > EK_UI_UNDO_BYTES)) {
    u32 drop = ui->undo_count > 1u ? ui->undo_offsets[1] : ek_ui_undo_end(ui);
    EK_MEM_MOVE(ui->undo, ui->undo + drop, ek_ui_undo_end(ui) - drop);
    for (u32 i = 1; i < ui->undo_count; i++) {
      ui->undo_offsets[i - 1u] = ui->undo_offsets[i] - drop;
      ui->undo_carets[i - 1u] = ui->undo_carets[i];
    }
    ui->undo_count--;
    if (ui->undo_pos) ui->undo_pos--;
  }
  if (4u + len > EK_UI_UNDO_BYTES) return;
  u32 at = ek_ui_undo_end(ui);
  EK_MEM_COPY(ui->undo + at, &len, 4);
  EK_MEM_COPY(ui->undo + at + 4u, buf, len);
  ui->undo_offsets[ui->undo_count] = at;
  ui->undo_carets[ui->undo_count] = caret;
  ui->undo_pos = ui->undo_count++;
}

// After an edit: a new state, or (typing in a run) the current one replaced.
static void ek_ui_undo_record(ek_ui_t *ui, const c8 *buf, u32 len, bool coalesce) {
  ui->undo_count = ui->undo_pos + 1u; // a new edit drops what could be redone
  if (coalesce && ui->undo_pos > 0) {
    ui->undo_count--;
    ui->undo_pos--;
  }
  ek_ui_undo_store(ui, buf, len, ui->caret);
}

static bool ek_ui_undo_apply(ek_ui_t *ui, c8 *buf, u32 cap, u32 *len, s32 dir) {
  s64 to = (s64)ui->undo_pos + dir;
  if (to < 0 || to >= (s64)ui->undo_count) return false;
  ui->undo_pos = (u32)to;
  u32 n;
  EK_MEM_COPY(&n, ui->undo + ui->undo_offsets[to], 4);
  n = EK_MIN(n, cap - 1u);
  EK_MEM_COPY(buf, ui->undo + ui->undo_offsets[to] + 4u, n);
  buf[n] = 0;
  *len = n;
  ui->caret = ui->anchor = EK_MIN(ui->undo_carets[to], n);
  return true;
}

// ---------------------------------------------------------------------------
// Metrics: the host's, or a single-line fallback through measure.

static ek_vec2_t ek_ui_caret_at(ek_ui_t *ui, sp_str_t text, const ek_ui_text_style_t *st, f32 wrap, u32 index) {
  if (ui->host.caret) return ui->host.caret(ui->host.user, text, st->font, st->size, wrap, index);
  return (ek_vec2_t){ ek_ui_measure(ui, (sp_str_t){ text.data, EK_MIN(index, text.len) }, st->font, st->size, 0.0f).x, 0.0f };
}

static u32 ek_ui_hit_at(ek_ui_t *ui, sp_str_t text, const ek_ui_text_style_t *st, f32 wrap, ek_vec2_t p) {
  if (ui->host.hit) return EK_MIN(ui->host.hit(ui->host.user, text, st->font, st->size, wrap, p), text.len);
  u32 best = 0;
  f32 best_d = 1e30f;
  for (u32 i = 0;; i = ek_ui_utf8_next(text.data, text.len, i)) {
    f32 d = ek_absf(ek_ui_caret_at(ui, text, st, wrap, i).x - p.x);
    if (d < best_d) {
      best_d = d;
      best = i;
    }
    if (i >= text.len) break;
  }
  return best;
}

// ---------------------------------------------------------------------------
// The editor

typedef struct {
  c8 *buf;
  u32 cap, len;
  bool multi;
} ek_ui_edit_t;

// Keys and typing for the field with the keyboard. Returns true when the text changed.
static bool ek_ui_edit_keys(ek_ui_t *ui, ek_ui_box_t *field, ek_ui_edit_t *ed, const ek_ui_text_style_t *st, f32 wrap,
                            f32 view_h) {
  c8 *buf = ed->buf;
  u32 cap = ed->cap;
  if (ui->undo_key.v != field->key.v) { // a new field: its history starts with what it holds
    ui->undo_key = field->key;
    ui->undo_count = ui->undo_pos = 0;
    ek_ui_undo_store(ui, buf, ed->len, ed->len);
  }
  if (ui->caret_reset) {
    ui->caret = ui->anchor = ed->len;
    ui->caret_reset = false;
    ui->caret_x_goal = -1.0f;
  }
  ui->caret = EK_MIN(ui->caret, ed->len);
  ui->anchor = EK_MIN(ui->anchor, ed->len);
  u32 keys = ui->in.keys;
  bool shift = (ui->in.mods & EK_MOD_SHIFT) != 0, word = (ui->in.mods & (EK_MOD_CTRL | EK_MOD_ALT)) != 0;
  bool changed = false, typed = false;
  if (keys & (EK_UI_KEY_UNDO | EK_UI_KEY_REDO)) {
    if (ek_ui_undo_apply(ui, buf, cap, &ed->len, (keys & EK_UI_KEY_REDO) ? 1 : -1)) changed = true;
    keys &= ~(u32)(EK_UI_KEY_UNDO | EK_UI_KEY_REDO);
  }
  if (keys & EK_UI_KEY_SELECT_ALL) {
    ui->anchor = 0;
    ui->caret = ed->len;
  }
  u32 lo = EK_MIN(ui->caret, ui->anchor), hi = EK_MAX(ui->caret, ui->anchor);
  if ((keys & (EK_UI_KEY_COPY | EK_UI_KEY_CUT)) && hi > lo) {
    ui->clip_out = (sp_str_t){ ek_arena_cstr(ui->frame, (sp_str_t){ buf + lo, hi - lo }), hi - lo };
  }
  if ((keys & EK_UI_KEY_CUT) && hi > lo) {
    ek_ui_text_replace(buf, cap, &ed->len, lo, hi, (sp_str_t){0});
    ui->caret = ui->anchor = lo;
    changed = true;
  }
  // Typing (and pasting) replaces the selection. One-line fields drop newlines and tabs.
  sp_str_t insert = ui->in.text;
  if ((keys & EK_UI_KEY_PASTE) && ui->clip_in.len) insert = ui->clip_in;
  c8 enter[1] = { '\n' };
  if ((keys & EK_UI_KEY_ENTER) && ed->multi && !insert.len) insert = (sp_str_t){ enter, 1 };
  // A text area's Tab: spaces to the next column of four; Shift+Tab takes up to four from the line's start.
  c8 spaces[4] = { ' ', ' ', ' ', ' ' };
  if ((keys & EK_UI_KEY_TAB) && ed->multi && !insert.len && !(ui->in.mods & EK_MOD_CTRL)) {
    u32 start = EK_MIN(ui->caret, ui->anchor);
    while (start > 0 && buf[start - 1u] != '\n') start--;
    if (shift) {
      u32 n = 0;
      while (n < 4u && start + n < ed->len && buf[start + n] == ' ') n++;
      if (n) {
        ek_ui_text_replace(buf, cap, &ed->len, start, start + n, (sp_str_t){0});
        ui->caret = ui->caret >= start + n ? ui->caret - n : start;
        ui->anchor = ui->anchor >= start + n ? ui->anchor - n : start;
        changed = true;
      }
    } else {
      insert = (sp_str_t){ spaces, 4u - (EK_MIN(ui->caret, ui->anchor) - start) % 4u };
    }
  }
  if (insert.len) {
    c8 *clean = EK_PUSH_ARRAY(ui->frame, c8, insert.len + 1u);
    u32 n = 0;
    for (u32 i = 0; i < insert.len; i++) {
      u8 c = (u8)insert.data[i];
      if (c == '\r') continue;
      if ((c >= 0x20u && c != 0x7Fu) || (ed->multi && (c == '\n' || c == '\t'))) clean[n++] = (c8)c;
    }
    lo = EK_MIN(ui->caret, ui->anchor);
    hi = EK_MAX(ui->caret, ui->anchor);
    ek_ui_text_replace(buf, cap, &ed->len, lo, hi, (sp_str_t){ clean, n });
    ui->caret = ui->anchor = EK_MIN(lo + n, ed->len);
    changed = true;
    typed = insert.len < 8 && !(keys & EK_UI_KEY_PASTE);
  }
  lo = EK_MIN(ui->caret, ui->anchor);
  hi = EK_MAX(ui->caret, ui->anchor);
  if (keys & (EK_UI_KEY_BACKSPACE | EK_UI_KEY_DELETE)) {
    if (hi > lo) {
      ek_ui_text_replace(buf, cap, &ed->len, lo, hi, (sp_str_t){0});
    } else if (keys & EK_UI_KEY_BACKSPACE) {
      u32 from = word ? ek_ui_word_left(buf, lo) : ek_ui_utf8_prev(buf, lo);
      ek_ui_text_replace(buf, cap, &ed->len, from, lo, (sp_str_t){0});
      lo = from;
    } else {
      u32 to = word ? ek_ui_word_right(buf, ed->len, lo) : ek_ui_utf8_next(buf, ed->len, lo);
      ek_ui_text_replace(buf, cap, &ed->len, lo, to, (sp_str_t){0});
    }
    ui->caret = ui->anchor = lo;
    changed = true;
  }
  // Moves (shift selects).
  sp_str_t text = { buf, ed->len };
  u32 moves = EK_UI_KEY_LEFT | EK_UI_KEY_RIGHT | EK_UI_KEY_HOME | EK_UI_KEY_END | EK_UI_KEY_UP | EK_UI_KEY_DOWN |
              EK_UI_KEY_PAGE_UP | EK_UI_KEY_PAGE_DOWN;
  if (keys & moves) {
    u32 c = ui->caret;
    bool vertical = (keys & (EK_UI_KEY_UP | EK_UI_KEY_DOWN | EK_UI_KEY_PAGE_UP | EK_UI_KEY_PAGE_DOWN)) && ed->multi;
    if (keys & EK_UI_KEY_LEFT) c = !shift && hi > lo ? lo : (word ? ek_ui_word_left(buf, c) : ek_ui_utf8_prev(buf, c));
    if (keys & EK_UI_KEY_RIGHT) c = !shift && hi > lo ? hi : (word ? ek_ui_word_right(buf, ed->len, c) : ek_ui_utf8_next(buf, ed->len, c));
    if (keys & (EK_UI_KEY_HOME | EK_UI_KEY_END)) {
      if (!ed->multi || word) {
        c = (keys & EK_UI_KEY_HOME) ? 0u : ed->len;
      } else { // the visual line's ends
        ek_vec2_t at = ek_ui_caret_at(ui, text, st, wrap, c);
        c = ek_ui_hit_at(ui, text, st, wrap, (ek_vec2_t){ (keys & EK_UI_KEY_HOME) ? -1e6f : 1e6f, at.y + 1.0f });
      }
    }
    if (vertical) {
      ek_vec2_t at = ek_ui_caret_at(ui, text, st, wrap, c);
      if (ui->caret_x_goal < 0.0f) ui->caret_x_goal = at.x;
      f32 lh = ek_ui_line_height(ui, st->font, st->size);
      f32 dy = (keys & EK_UI_KEY_UP) ? -lh : (keys & EK_UI_KEY_DOWN) ? lh : (keys & EK_UI_KEY_PAGE_UP) ? -view_h : view_h;
      f32 y = at.y + dy + lh * 0.5f;
      c = y < 0.0f ? 0u : ek_ui_hit_at(ui, text, st, wrap, (ek_vec2_t){ ui->caret_x_goal, y });
    } else {
      ui->caret_x_goal = -1.0f;
    }
    if (!ed->multi && (keys & (EK_UI_KEY_UP | EK_UI_KEY_PAGE_UP))) c = 0;
    if (!ed->multi && (keys & (EK_UI_KEY_DOWN | EK_UI_KEY_PAGE_DOWN))) c = ed->len;
    ui->caret = c;
    if (!shift) ui->anchor = c;
  }
  if ((keys & EK_UI_KEY_ENTER) && !ed->multi) ui->focus = (ek_ui_key_t){0}; // done
  if (changed && !(ui->in.keys & (EK_UI_KEY_UNDO | EK_UI_KEY_REDO))) {
    // Typing in a run is one undo step; a pause, a paste or a delete starts another.
    bool coalesce = typed && ui->time - ui->undo_time < 0.8 && ui->undo_pos > 0;
    ek_ui_undo_record(ui, buf, ed->len, coalesce);
    ui->undo_time = ui->time;
  }
  if (keys || ui->in.text.len) ui->blink = 0.0f;
  return changed;
}

// The field's box, the text box inside it, the caret and the selection.
static ek_ui_signal_t ek_ui_edit_widget(ek_ui_t *ui, sp_str_t label, c8 *buf, u32 cap, bool multi, f32 height) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  u32 len = 0;
  while (buf && len + 1u < cap && buf[len]) len++;
  f32 h = ek_ui_row_h(ui);
  ek_ui_box_t *f = ek_ui_box_begin(ui, label, &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(.min = 40), .height = multi ? (height > 0.0f ? EK_UI_FIXED(height) : EK_UI_FIT(.min = h * 3.0f)) : EK_UI_FIXED(h),
    .padding = multi ? EK_UI_PAD_XY(t->padding * 0.75f, t->padding * 0.5f) : EK_UI_PAD_XY(t->padding * 0.75f, 0),
    .radius = t->radius, .border_width = t->border_width, .direction = EK_UI_COLUMN,
    .scroll_x = !multi, .scroll_y = multi && height > 0.0f, .align_y = multi ? EK_UI_ALIGN_START : EK_UI_ALIGN_CENTER,
    .flags = EK_UI_CLICKABLE | EK_UI_TEXT_INPUT | EK_UI_OPAQUE | EK_UI_NAV | EK_UI_HOT_EFFECTS | (multi ? EK_UI_MULTILINE : 0u),
    .kind = EK_UI_KIND_FIELD,
    .cursor = EK_CURSOR_TEXT });
  ek_ui_signal_t s = ek_ui_signal(ui, f);
  // Activated from the keyboard or a pad: start editing.
  if (ui->edit_next || (s.focused && ui->nav_activate && ui->nav.v == f->key.v)) {
    ui->edit_next = false;
    ui->focus = f->key;
    ui->caret_reset = true;
    ek_ui_keyboard_start(ui, f->key, ui->by_pad);
  } else if (ui->focus.v == f->key.v && ui->osk_mode == EK_UI_KEYBOARD_ALWAYS) {
    ek_ui_keyboard_start(ui, f->key, false);
  }
  bool editing = ui->focus.v == f->key.v && buf && cap;
  ek_ui_text_style_t st = ek_ui_text_resolve(ui, multi ? &(ek_ui_text_style_t){ .font = t->mono_font.v ? t->mono_font : t->font } : NULL);
  // Last frame's text box gives the wrap width and where the text starts.
  ek_ui_key_t text_key = ek_ui_key_mix(f->key, "##text");
  u32 tbi = ek_ui_find(ui, text_key);
  ek_rect_t trect = tbi ? ui->boxes[tbi].rect : f->rect;
  f32 wrap = multi ? EK_MAX(trect.width, 1.0f) : 0.0f;
  f32 view_h = f->rect.height - f->desc.padding.top - f->desc.padding.bottom;
  ek_ui_edit_t ed = { buf, cap, len, multi };
  if (editing && ek_ui_edit_keys(ui, f, &ed, &st, wrap, view_h)) s.changed = true;
  s.submitted = editing && !ui->focus.v;
  len = ed.len;
  sp_str_t text = { buf ? buf : "", len };
  // The mouse places the caret and drags a selection; double click selects a word, triple (or ctrl+a) all.
  if (buf && (s.pressed || (s.down && editing)) && !ui->nav_activate) {
    ek_vec2_t p = { ui->in.mouse.x - trect.x, ui->in.mouse.y - trect.y };
    u32 at = ek_ui_hit_at(ui, text, &st, wrap, p);
    ui->caret = at;
    if (s.pressed && !(ui->in.mods & EK_MOD_SHIFT)) ui->anchor = at;
    ui->caret_reset = false;
    ui->caret_x_goal = -1.0f;
    ui->blink = 0.0f;
  }
  if (s.double_clicked && buf) {
    ui->anchor = ek_ui_word_left(buf, ui->caret);
    while (ui->anchor < len && !ek_ui_word_char(buf[ui->anchor]) && buf[ui->anchor] != ' ') ui->anchor++;
    u32 end = ui->caret;
    while (end < len && ek_ui_word_char(buf[end])) end++;
    ui->caret = end;
  }
  f32 focus = editing ? 1.0f : 0.0f;
  f32 fa = ek_ui_animate(ui, f, focus);
  f->desc.background = t->field;
  f->desc.border = ek_ui_mix(ek_ui_mix(t->border, t->text_weak, f->hot * 0.4f), t->focus_border, fa);
  // The text (or the label as a placeholder), with the caret and selection floating on it.
  bool empty = !len;
  sp_str_t shown = empty ? (ui->edit_no_placeholder ? (sp_str_t){0} : ek_ui_display(label)) : text;
  ek_ui_box_t *tb = ek_ui_box_begin_key(ui, text_key, sp_str_lit("##text"), &(ek_ui_box_desc_t){
    .width = multi ? EK_UI_GROW() : EK_UI_FIT(), .flags = multi ? 0u : EK_UI_NO_WRAP, .kind = EK_UI_KIND_LABEL });
  ek_ui_box_set_text(ui, tb, shown);
  tb->text_style = st;
  if (empty) tb->text_style.color = ek_ui_alpha(t->text_weak, editing ? 0.6f : 1.0f);
  if (editing) {
    f32 k = 1.0f / ui->in.scale;
    f32 lh = ek_ui_line_height(ui, st.font, st.size);
    ek_vec2_t cp = ek_ui_caret_at(ui, text, &st, wrap, ui->caret);
    u32 lo = EK_MIN(ui->caret, ui->anchor), hi = EK_MAX(ui->caret, ui->anchor);
    if (hi > lo) {
      ek_vec2_t a = ek_ui_caret_at(ui, text, &st, wrap, lo), b = ek_ui_caret_at(ui, text, &st, wrap, hi);
      // One rect per line the selection touches.
      for (f32 y = a.y; y <= b.y + 0.5f; y += lh) {
        f32 x0 = y == a.y ? a.x : 0.0f;
        f32 x1 = ek_absf(y - b.y) < 0.5f ? b.x : (multi ? EK_MAX(wrap, x0 + 6.0f) : b.x);
        if (x1 - x0 < 1.0f) x1 = x0 + 4.0f; // a newline in the selection still shows
        ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
          .width = EK_UI_FIXED((x1 - x0) * k), .height = EK_UI_FIXED(lh * k), .radius = 0.4f * t->font_size * 0.75f,
          .background = t->selection,
          .kind = EK_UI_KIND_SELECTION,
          .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_LEFT_TOP, .to = EK_UI_LEFT_TOP, .offset = { x0 * k, y * k } } });
        ek_ui_box_end(ui);
        if (y > b.y + 0.5f || lh <= 0.0f) break;
      }
    }
    // The caret: no blink; a comet trail from where it was (easing
    // at the hover rate) to where it is, bright at the caret, a tenth at the tail.
    if (ui->caret_anim_key != f->key.v || ui->caret_reset) {
      ui->caret_anim_key = f->key.v;
      ui->caret_anim = cp;
    }
    if (ek_absf(ui->caret_anim.y - cp.y) > 0.5f) ui->caret_anim = (ek_vec2_t){ ui->caret_anim.x, cp.y }; // another line: x only
    ui->caret_anim.x += (cp.x - ui->caret_anim.x) * ui->rate;
    if (ek_absf(cp.x - ui->caret_anim.x) < 0.5f || s.down) ui->caret_anim.x = cp.x;
    f32 thick = EK_MAX(1.0f, ek_floorf(st.size / ui->in.scale / 10.0f));
    f32 tail = ui->caret_anim.x, x0 = EK_MIN(tail, cp.x), x1 = EK_MAX(tail, cp.x) + thick * ui->in.scale;
    if (x1 - x0 > 1.5f) {
      ek_color_t bright = ek_ui_alpha(t->cursor, 0.25f), dim = ek_ui_alpha(t->cursor, 0.025f);
      bool right = cp.x >= tail; // the caret at the right end
      ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
        .width = EK_UI_FIXED((x1 - x0) * k), .height = EK_UI_FIXED(lh * k), .radius = 0.2f * t->font_size * 0.75f,
        .corners = { right ? dim : bright, right ? bright : dim, right ? bright : dim, right ? dim : bright },
        .kind = EK_UI_KIND_CARET,
        .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_LEFT_TOP, .to = EK_UI_LEFT_TOP, .offset = { x0 * k, cp.y * k } } });
      ek_ui_box_end(ui);
    }
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(thick), .height = EK_UI_FIXED(lh * k), .background = t->cursor,
      .kind = EK_UI_KIND_CARET,
      .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_LEFT_TOP, .to = EK_UI_LEFT_TOP, .offset = { cp.x * k, cp.y * k } } });
    ek_ui_box_end(ui);
    // The IME's window goes under the caret.
    ui->ime_valid = true;
    ui->ime_rect = (ek_rect_t){ trect.x + cp.x, trect.y + cp.y, 2.0f, lh };
    // Keep the caret in view.
    f32 view_w = f->rect.width - f->desc.padding.left - f->desc.padding.right;
    if (!multi && view_w > 0.0f) {
      f32 sx = f->scroll_target.x;
      if (cp.x - sx > view_w - 2.0f) sx = cp.x - view_w + 2.0f;
      if (cp.x < sx) sx = cp.x;
      f->scroll_target.x = f->scroll.x = EK_MAX(sx, 0.0f);
    } else if (multi && view_h > 0.0f && f->desc.scroll_y && (s.changed || ui->in.keys)) {
      f32 sy = f->scroll_target.y;
      if (cp.y + lh - sy > view_h) sy = cp.y + lh - view_h;
      if (cp.y < sy) sy = cp.y;
      f->scroll_target.y = EK_MAX(sy, 0.0f);
    }
  } else if (!multi) {
    f->scroll_target.x = 0.0f;
  }
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  return s;
}

// In a form: the label in the form's column, no placeholder.
static ek_ui_signal_t ek_ui_edit_labelled(ek_ui_t *ui, sp_str_t label, c8 *buf, u32 cap, bool multi, f32 height) {
  if (!ui->form_depth) return ek_ui_edit_widget(ui, label, buf, cap, multi, height);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .gap = ek_ui_theme(ui)->gap,
                                                          .align_y = multi ? EK_UI_ALIGN_START : EK_UI_ALIGN_CENTER });
  ek_ui_label_left(ui, ek_ui_display(label));
  ui->edit_no_placeholder = true;
  ek_ui_signal_t s = ek_ui_edit_widget(ui, label, buf, cap, multi, height);
  ui->edit_no_placeholder = false;
  ek_ui_box_end(ui);
  return s;
}

ek_ui_signal_t ek_ui_text_field(ek_ui_t *ui, sp_str_t label, c8 *buf, u32 cap) {
  return ek_ui_edit_labelled(ui, label, buf, cap, false, 0.0f);
}

void ek_ui_edit_next(ek_ui_t *ui) { ui->edit_next = true; }

ek_ui_signal_t ek_ui_text_area(ek_ui_t *ui, sp_str_t label, c8 *buf, u32 cap, f32 height) {
  return ek_ui_edit_labelled(ui, label, buf, cap, true, height);
}
