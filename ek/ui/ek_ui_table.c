// Tables (ek_ui.h): a header row of columns, then a body of rows of cells.
// Column widths live in the header cells' boxes (fvalue, logical pixels) and
// the sort in the table's box (value: column + 1 | descending << 16).
// Pure, like the rest of the core.

static ek_ui_table_frame_t *ek_ui_table_top(ek_ui_t *ui) {
  EK_ASSERT(ui->table_depth && "a table call outside ek_ui_table_begin/end");
  return ui->table_depth ? &ui->tables[ui->table_depth - 1u] : NULL;
}

void ek_ui_table_begin(ek_ui_t *ui, sp_str_t key, const ek_ui_column_t *columns, u32 count, const ek_ui_table_t *opts) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_table_t o = opts ? *opts : (ek_ui_table_t){0};
  count = EK_MIN(count, EK_UI_TABLE_COLUMNS);
  EK_ASSERT(ui->table_depth < EK_UI_TABLES && "ui tables nested too deep");
  ek_ui_table_frame_t *tf = &ui->tables[EK_MIN(ui->table_depth, EK_UI_TABLES - 1u)];
  ui->table_depth++;
  *tf = (ek_ui_table_frame_t){ .count = count, .scrolls = o.height > 0.0f, .stripes = !o.no_stripes,
                               .row_h = o.row_height > 0.0f ? o.row_height : ek_floorf(ek_ui_row_h(ui) / ui->in.scale + 2.0f) };
  ek_ui_box_t *box = ek_ui_box_begin(ui, key, &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .direction = EK_UI_COLUMN, .background = t->background, .border = t->border, .border_width = 1,
    .radius = t->radius, .clip = true, .kind = EK_UI_KIND_TABLE });
  tf->box = (u32)(box - ui->boxes);
  u64 sv = box->value;
  tf->sort = (ek_ui_sort_t){ .column = (u32)(sv & 0xFFFFu) ? (u32)(sv & 0xFFFFu) - 1u : 0u, .descending = (sv >> 16) & 1u,
                             .sorted = (sv & 0xFFFFu) != 0u };
  ek_ui_key_t body_key = ek_ui_key_mix(box->key, "##body");
  ek_ui_box_begin(ui, sp_str_lit("##header"), &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .height = EK_UI_FIXED(ek_floorf(ek_ui_row_h(ui) / ui->in.scale + 2.0f)), .background = t->background_alt,
    .kind = EK_UI_KIND_HEADER });
  for (u32 c = 0; c < count; c++) {
    const ek_ui_column_t *col = &columns[c];
    c8 name[8];
    sp_str_r kn = sp_fmt_buf(name, sizeof(name), "##c{}", sp_fmt_uint(c));
    bool fixed = col->width > 0.0f;
    bool sorted_here = tf->sort.sorted && tf->sort.column == c;
    ek_ui_box_t *h = ek_ui_box_begin(ui, kn.value, &(ek_ui_box_desc_t){
      .width = EK_UI_GROW(), .height = EK_UI_GROW(), .padding = EK_UI_PAD_XY(8, 0), .gap = 4, .align_y = EK_UI_ALIGN_CENTER,
      .flags = col->no_sort ? 0u : EK_UI_CLICKABLE | EK_UI_HOT_EFFECTS, .clip = true, .kind = EK_UI_KIND_HEADER });
    if (h->frames <= 1 || h->fvalue <= 0.0f) h->fvalue = col->width;
    if (fixed) h->desc.width = EK_UI_FIXED(h->fvalue * ui->in.scale);
    tf->width[c] = fixed ? h->fvalue : 0.0f;
    ek_ui_signal_t hs = ek_ui_signal(ui, h);
    if (hs.clicked && !col->no_sort) {
      tf->sort.descending = sorted_here ? !tf->sort.descending : false;
      tf->sort.column = c;
      tf->sort.sorted = true;
      tf->sort.changed = true;
      box->value = (u64)(c + 1u) | (u64)tf->sort.descending << 16;
      sorted_here = true;
    }
    ek_ui_text_box(ui, (sp_str_t){0}, sp_cstr_as_str(col->name ? col->name : ""),
                   &(ek_ui_text_style_t){ .color = sorted_here ? t->text : t->text_weak }, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
    if (sorted_here) {
      ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
        .width = EK_UI_FIXED(10), .height = EK_UI_FIXED(10), .icon = tf->sort.descending ? EK_UI_ICON_ARROW_DOWN : EK_UI_ICON_ARROW_UP,
        .icon_t = 1, .icon_color = t->accent, .kind = EK_UI_KIND_ICON });
      ek_ui_box_end(ui);
    }
    // The edge: drag to resize, double click for the first width; a line between columns.
    if (fixed && !col->no_resize) {
      ek_ui_box_t *edge = ek_ui_box_begin(ui, sp_str_lit("##edge"), &(ek_ui_box_desc_t){
        .width = EK_UI_FIXED(7), .height = EK_UI_PERCENT(1), .flags = EK_UI_CLICKABLE, .kind = EK_UI_KIND_SPLITTER,
        .cursor = EK_CURSOR_RESIZE_EW, .padding = { 3, 3, 4, 4 },
        .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_RIGHT_TOP, .to = EK_UI_RIGHT_TOP, .offset = { 0, 0 } } });
      ek_ui_signal_t es = ek_ui_signal(ui, edge);
      if (es.down) h->fvalue = EK_MAX(h->fvalue + es.drag.x / ui->in.scale, 24.0f);
      if (es.double_clicked) h->fvalue = col->width;
      ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
        .width = EK_UI_GROW(), .height = EK_UI_GROW(), .background = ek_ui_mix(t->border, t->accent, EK_MAX(edge->hot, edge->active)) });
      ek_ui_box_end(ui);
      ek_ui_box_end(ui);
    }
    ek_ui_box_end(ui);
  }
  ek_ui_box_end(ui);
  ek_ui_box_desc_t body = { .width = EK_UI_GROW(), .height = tf->scrolls ? EK_UI_FIXED(o.height) : EK_UI_FIT(),
                            .direction = EK_UI_COLUMN, .scroll_y = tf->scrolls };
  ek_ui_box_t *b = tf->scrolls ? ek_ui_scroll_begin_key(ui, body_key, sp_str_lit("##body"), &body)
                               : ek_ui_box_begin_key(ui, body_key, sp_str_lit("##body"), &body);
  tf->body = (u32)(b - ui->boxes);
}

ek_ui_sort_t ek_ui_table_sort(ek_ui_t *ui) {
  ek_ui_table_frame_t *tf = ek_ui_table_top(ui);
  return tf ? tf->sort : (ek_ui_sort_t){0};
}

static void ek_ui_table_close_row(ek_ui_t *ui, ek_ui_table_frame_t *tf) {
  if (tf->cell_open) ek_ui_box_end(ui);
  if (tf->row_open) ek_ui_box_end(ui);
  tf->cell_open = tf->row_open = false;
}

void ek_ui_table_rows(ek_ui_t *ui, u32 count, u32 *first, u32 *last) {
  ek_ui_table_frame_t *tf = ek_ui_table_top(ui);
  *first = 0;
  *last = count;
  if (!tf || !tf->scrolls) return;
  ek_ui_box_t *b = ek_ui_at(ui, tf->body);
  f32 rh = tf->row_h * ui->in.scale;
  f32 view = b->frames > 1 ? b->rect.height : b->desc.height.value;
  u32 f = (u32)EK_MAX(ek_floorf(b->scroll.y / rh), 0.0f);
  f = EK_MIN(f, count);
  u32 l = EK_MIN(count, f + (u32)ek_ceilf(view / rh) + 2u); // one more each way: navigation reaches it
  f = f > 0u ? f - 1u : 0u;
  if (f) {
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .height = EK_UI_FIXED(tf->row_h * (f32)f) });
    ek_ui_box_end(ui);
  }
  tf->rows = f;
  tf->tail = count - l;
  *first = f;
  *last = l;
}

// Scrolls the least that puts the row (its place in the program's order) in
// view: keyboard selection in a long table.
void ek_ui_table_show_row(ek_ui_t *ui, u32 row) {
  ek_ui_table_frame_t *tf = ek_ui_table_top(ui);
  if (!tf || !tf->scrolls) return;
  ek_ui_box_t *b = ek_ui_at(ui, tf->body);
  if (b->frames <= 1) return; // no height yet
  f32 rh = tf->row_h * ui->in.scale, top = (f32)row * rh, y = b->scroll_target.y;
  if (top < y) y = top;
  else if (top + rh > y + b->rect.height) y = top + rh - b->rect.height;
  b->scroll_target.y = EK_MAX(y, 0.0f);
}

ek_ui_signal_t ek_ui_table_row(ek_ui_t *ui, u64 id, bool selected) {
  ek_ui_table_frame_t *tf = ek_ui_table_top(ui);
  if (!tf) return (ek_ui_signal_t){0};
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_table_close_row(ui, tf);
  ek_ui_key_t key = { ek_ui_at(ui, tf->body)->key.v ^ ((id + 1u) * 0x9E3779B97F4A7C15ull) };
  bool odd = (tf->rows++ & 1u) != 0u;
  ek_ui_box_t *row = ek_ui_box_begin_key(ui, key, sp_str_lit("##row"), &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .height = EK_UI_FIXED(tf->row_h), .align_y = EK_UI_ALIGN_CENTER,
    .background = selected ? ek_ui_alpha(t->accent, 0.3f) : (tf->stripes && odd ? ek_ui_alpha(t->hover, 0.025f) : (ek_color_t){0}),
    .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_HOT_EFFECTS | (selected ? EK_UI_SELECTED : 0u), .kind = EK_UI_KIND_ROW });
  tf->row_open = true;
  tf->cell = 0;
  return ek_ui_signal(ui, row);
}

void ek_ui_table_cell(ek_ui_t *ui) {
  ek_ui_table_frame_t *tf = ek_ui_table_top(ui);
  if (!tf) return;
  EK_ASSERT(tf->row_open && "ek_ui_table_cell before ek_ui_table_row");
  if (tf->cell_open) ek_ui_box_end(ui);
  u32 c = tf->cell++;
  f32 w = c < tf->count ? tf->width[c] : 0.0f;
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = w > 0.0f ? EK_UI_FIXED(w) : EK_UI_GROW(), .height = EK_UI_GROW(), .padding = EK_UI_PAD_XY(8, 0), .gap = 4,
    .align_y = EK_UI_ALIGN_CENTER, .clip = true });
  tf->cell_open = true;
}

void ek_ui_table_end(ek_ui_t *ui) {
  ek_ui_table_frame_t *tf = ek_ui_table_top(ui);
  if (!tf) return;
  ek_ui_table_close_row(ui, tf);
  if (tf->tail) {
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .height = EK_UI_FIXED(tf->row_h * (f32)tf->tail) });
    ek_ui_box_end(ui);
  }
  if (tf->scrolls) ek_ui_scroll_end(ui);
  else ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  ui->table_depth--;
}
