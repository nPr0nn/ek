// The inspector: widgets for any value described with EK_REFLECT (base/ek_reflect.h). Pure, like the other widgets.

// "item_count" as "Item count", "WEAPON_LONG_BOW" (skip 7) as "Long bow". Copied into arena, with tail after it.
static const c8 *ek_ui_inspect_name(ek_arena_t *arena, const c8 *name, u32 skip, const c8 *tail) {
  u32 n = sp_cstr_len(name) - skip, more = sp_cstr_len(tail);
  c8 *out = EK_PUSH_ARRAY(arena, c8, n + more + 1u);
  bool shouted = true;
  for (u32 i = 0; i < n; i++) shouted = shouted && !(name[skip + i] >= 'a' && name[skip + i] <= 'z');
  for (u32 i = 0; i < n; i++) {
    c8 c = name[skip + i];
    if (c == '_') c = ' ';
    else if (i == 0 && c >= 'a' && c <= 'z') c = (c8)(c - 'a' + 'A');
    else if (i > 0 && shouted && c >= 'A' && c <= 'Z') c = (c8)(c - 'A' + 'a');
    out[i] = c;
  }
  EK_MEM_COPY(out + n, tail, more);
  return out;
}

// How much every value of an enum starts with, up to a _: "WEAPON_".
static u32 ek_ui_inspect_prefix(const ek_type_t *t) {
  const c8 *first = t->values[0].name;
  u32 same = t->count > 1 ? sp_cstr_len(first) : 0u;
  for (u32 i = 1; i < t->count; i++) {
    u32 n = 0;
    while (n < same && t->values[i].name[n] == first[n]) n++;
    same = n;
  }
  while (same && first[same - 1u] != '_') same--;
  return same;
}

static bool ek_ui_inspect_struct(ek_ui_t *ui, ek_arena_t *arena, const ek_type_t *type, u8 *value, ek_reflect_limits_t outer);

// One number: a slider between limits, else a drag. label may be only a key ("##x").
static ek_ui_signal_t ek_ui_inspect_number(ek_ui_t *ui, sp_str_t label, const ek_type_t *t, u8 *p, ek_reflect_limits_t l) {
  bool is_float = !ek_type_is_int(t), limited = ek_reflect_limited(l);
  ek_reflect_number_t n = ek_reflect_read(t, p);
  f64 v = ek_reflect_as_f64(n);
  ek_ui_signal_t s = {0};
  if (!is_float && n.magnitude > 1ull << 52) { // a drag counts in f64 and would lose the low digits
    c8 buf[32];
    sp_str_r text = sp_fmt_buf(buf, sizeof buf, "{}{}", sp_fmt_cstr(n.negative ? "-" : ""), sp_fmt_uint(n.magnitude));
    ek_ui_form_row_begin(ui, label);
    if (!text.err) ek_ui_text_weak(ui, text.value);
    ek_ui_form_row_end(ui);
    return s;
  }
  if (is_float && limited) {
    f32 x = (f32)v;
    s = ek_ui_slider(ui, label, &x, (f32)l.min, (f32)l.max);
    if (s.changed) v = (f64)x;
    if (s.changed && l.step > 0.0) { // back on a step
      u64 steps = (u64)EK_MAX((v - l.min) / l.step + 0.5, 0.0);
      v = l.min + (f64)steps * l.step;
    }
  } else {
    f64 speed = l.step > 0.0 ? l.step : is_float ? 0.01 : 0.1;
    s = ek_ui_drag_impl(ui, label, &v, speed, limited ? l.min : 0.0, limited ? l.max : 0.0, !is_float);
  }
  if (s.changed) ek_reflect_write(t, p, (ek_reflect_number_t){ .is_float = true, .f = v });
  return s;
}

// Structs that fit on a row: up to four numbers (vectors, rectangles).
static bool ek_ui_inspect_is_row(const ek_type_t *t) {
  for (u32 i = 0; i < t->count; i++) {
    if (t->fields[i].count != 1 || !ek_type_is_number(ek_field_type(&t->fields[i]))) return false;
  }
  return t->count <= 4;
}

static bool ek_ui_inspect_one(ek_ui_t *ui, ek_arena_t *arena, sp_str_t label, const ek_type_t *t, u8 *p, ek_reflect_limits_t l, const c8 *help, bool open) {
  ek_ui_signal_t s = {0};
  bool changed = false;
  if (t->kind == EK_TYPE_STRUCT && sp_cstr_equal(t->name, "ek_color_t")) {
    ek_color_t c;
    EK_MEM_COPY(&c, p, sizeof c);
    ek_ui_form_row_begin(ui, label);
    s = ek_ui_color(ui, sp_str_lit("##color"), &c);
    ek_ui_form_row_end(ui);
    if (s.changed) EK_MEM_COPY(p, &c, sizeof c);
  } else if (t->kind == EK_TYPE_STRUCT && ek_ui_inspect_is_row(t)) {
    ek_ui_form_row_begin(ui, label);
    u32 forms = ui->form_depth; // the row's numbers have no labels to line up
    ui->form_depth = 0;
    for (u32 i = 0; i < t->count; i++) {
      const ek_field_t *f = &t->fields[i];
      c8 key[EK_REFLECT_NAME + 3u];
      sp_str_r k = sp_fmt_buf(key, sizeof key, "##{}", sp_fmt_cstr(f->name));
      ek_reflect_limits_t fl = ek_reflect_limits(f, l);
      // Drags even between limits: a slider needs more room than a quarter of a row.
      const ek_type_t *ft = ek_field_type(f);
      f64 v = ek_reflect_as_f64(ek_reflect_read(ft, p + f->offset));
      ek_ui_signal_t one = ek_ui_drag_impl(ui, k.err ? (sp_str_t){0} : k.value, &v, fl.step > 0.0 ? fl.step : ek_type_is_int(ft) ? 0.1 : 0.01,
                                           ek_reflect_limited(fl) ? fl.min : 0.0, ek_reflect_limited(fl) ? fl.max : 0.0, ek_type_is_int(ft));
      if (one.changed) ek_reflect_write(ft, p + f->offset, (ek_reflect_number_t){ .is_float = true, .f = v });
      changed = changed || one.changed;
      if (i == 0 || one.hovered) s = one;
    }
    ui->form_depth = forms;
    ek_ui_form_row_end(ui);
  } else if (t->kind == EK_TYPE_STRUCT) {
    if (ek_ui_collapsing(ui, label, open)) {
      ek_ui_box_begin(ui, label, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .direction = EK_UI_COLUMN, .gap = ek_ui_theme(ui)->gap, .padding = { 14, 0, 0, 0 } });
      changed = ek_ui_inspect_struct(ui, arena, t, p, l);
      ek_ui_box_end(ui);
    }
    return changed;
  } else if (t->kind == EK_TYPE_BOOL) {
    bool on = *p != 0;
    ek_ui_form_row_begin(ui, label);
    c8 key[EK_REFLECT_NAME * 2u + 3u];
    sp_str_r k = sp_fmt_buf(key, sizeof key, "##{}", sp_fmt_str(label));
    s = ek_ui_checkbox(ui, k.err ? sp_str_lit("##on") : k.value, &on);
    ek_ui_form_row_end(ui);
    if (s.changed) *p = on;
  } else if (t->kind == EK_TYPE_ENUM) {
    u32 skip = ek_ui_inspect_prefix(t), at = ek_type_value_index(t, p);
    const c8 **names = EK_PUSH_ARRAY(arena, const c8 *, t->count);
    for (u32 i = 0; i < t->count; i++) names[i] = ek_ui_inspect_name(arena, t->values[i].name, skip, "");
    s = ek_ui_dropdown(ui, label, names, t->count, &at);
    if (s.changed && at < t->count) EK_MEM_COPY(p, &t->values[at].value, t->size);
  } else if (ek_type_is_number(t)) {
    s = ek_ui_inspect_number(ui, label, t, p, l);
  }
  if (help) ek_ui_tooltip(ui, s, sp_cstr_as_str(help));
  return changed || s.changed;
}

static bool ek_ui_inspect_struct(ek_ui_t *ui, ek_arena_t *arena, const ek_type_t *type, u8 *value, ek_reflect_limits_t outer) {
  bool changed = false;
  for (u32 i = 0; i < type->count; i++) {
    const ek_field_t *f = &type->fields[i];
    const ek_type_t *t = ek_field_type(f);
    if ((f->flags & EK_FIELD_HIDDEN) || t->kind == EK_TYPE_RAW || ek_json_is_len(type, f)) continue;
    c8 key[EK_REFLECT_NAME + 4u];
    sp_str_r tail = sp_fmt_buf(key, sizeof key - 1u, "###{}", sp_fmt_cstr(f->name)); // the key is the name alone
    key[tail.err ? 0 : tail.value.len] = 0;
    const c8 *label = ek_ui_inspect_name(arena, f->label ? f->label : f->name, 0, key);
    ek_reflect_limits_t l = ek_reflect_limits(f, outer);
    u8 *p = value + f->offset;
    ek_ui_disabled_push(ui, (f->flags & EK_FIELD_READ_ONLY) != 0);
    if (t->kind == EK_TYPE_CHAR) {
      ek_ui_signal_t s = ek_ui_text_field(ui, sp_cstr_as_str(label), (c8 *)p, f->count);
      if (f->help) ek_ui_tooltip(ui, s, sp_cstr_as_str(f->help));
      changed = changed || s.changed;
    } else if (f->count == 1 && !f->len) {
      changed = ek_ui_inspect_one(ui, arena, sp_cstr_as_str(label), t, p, l, f->help, true) || changed;
    } else if (ek_ui_collapsing(ui, sp_cstr_as_str(label), ek_field_used(type, f, value) <= 8)) {
      ek_ui_box_begin(ui, sp_cstr_as_str(label), &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .direction = EK_UI_COLUMN, .gap = ek_ui_theme(ui)->gap, .padding = { 14, 0, 0, 0 } });
      const ek_field_t *len = f->len ? ek_type_field(type, sp_cstr_as_str(f->len)) : NULL;
      if (len) {
        s32 used = (s32)ek_field_used(type, f, value);
        if (ek_ui_stepper(ui, sp_str_lit("Count"), &used, 0, (s32)EK_MIN(f->count, 0x7FFFFFFFu)).changed) {
          ek_reflect_write(ek_field_type(len), value + len->offset, (ek_reflect_number_t){ .magnitude = (u64)used });
          changed = true;
        }
      }
      u32 used = ek_field_used(type, f, value);
      for (u32 k = 0; k < EK_MIN(used, EK_UI_INSPECT_MOST); k++) {
        c8 index[32];
        sp_str_r at = sp_fmt_buf(index, sizeof index, "{}", sp_fmt_uint(k));
        if (!at.err) changed = ek_ui_inspect_one(ui, arena, at.value, t, p + k * t->size, l, f->help, false) || changed;
      }
      if (used > EK_UI_INSPECT_MOST) ek_ui_labelf(ui, "and {} more", sp_fmt_uint(used - EK_UI_INSPECT_MOST));
      ek_ui_box_end(ui);
    }
    ek_ui_disabled_pop(ui);
  }
  return changed;
}

bool ek_ui_inspect(ek_ui_t *ui, sp_str_t key, const ek_type_t *type, void *value) {
  EK_ASSERT(type->kind == EK_TYPE_STRUCT);
  ek_reflect_assert(type);
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_ui_form_begin(ui, key);
  bool changed = ek_ui_inspect_struct(ui, t.arena, type, value, (ek_reflect_limits_t){0});
  ek_ui_form_end(ui);
  ek_temp_end(t);
  return changed;
}
