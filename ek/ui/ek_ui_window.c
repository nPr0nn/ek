// Windows, tab bars and docking (ek_ui.h). A window is a floating box with a
// global key (its title): where the user put it, its size and whether it is
// collapsed live in that box. Docking lives in the UI itself (fixed tables:
// nodes of dockspaces, and what windows were last seen with which titles),
// because a docked window's box isn't built while its tab is hidden.
// Dragging a window (by its title, or a tab out of a dock) is the UI's own
// state, so it keeps going whichever box is under the mouse. Pure, like the
// core. Unity fragment after ek_ui_popup.c.

// ---------------------------------------------------------------------------
// Docking's tables

static s32 ek_ui_dock_window_find(ek_ui_t *ui, u64 key, bool make) {
  s32 free_slot = -1;
  for (u32 i = 0; i < EK_UI_DOCK_WINDOWS; i++) {
    if (ui->dock_windows[i].key == key) return (s32)i;
    if (free_slot < 0 && (!ui->dock_windows[i].key || ui->dock_windows[i].frame + 600u < ui->frame_index)) free_slot = (s32)i;
  }
  if (!make || free_slot < 0) return -1;
  ui->dock_windows[free_slot] = (ek_ui_dock_window_t){ .key = key, .frame = ui->frame_index };
  return free_slot;
}

static void ek_ui_dock_window_title(ek_ui_t *ui, s32 w, sp_str_t title) {
  ek_ui_dock_window_t *d = &ui->dock_windows[w];
  sp_str_t shown = ek_ui_display(title);
  d->title_len = EK_MIN(shown.len, (u32)sizeof(d->title) - 1u);
  while (d->title_len && ((u8)shown.data[d->title_len] & 0xC0u) == 0x80u && d->title_len < shown.len) d->title_len--;
  EK_MEM_COPY(d->title, shown.data, d->title_len);
  d->title[d->title_len] = 0;
}

static s32 ek_ui_dock_alloc(ek_ui_t *ui, u64 space) {
  for (u32 i = 0; i < EK_UI_DOCK_NODES; i++) {
    if (!ui->dock[i].space) {
      ui->dock[i] = (ek_ui_dock_node_t){ .space = space, .ratio = 0.5f };
      return (s32)i;
    }
  }
  return -1;
}

static s32 ek_ui_dock_root(ek_ui_t *ui, u64 space, bool make) {
  for (u32 i = 0; i < EK_UI_DOCK_NODES; i++) {
    if (ui->dock[i].space == space && !ui->dock[i].parent) return (s32)i;
  }
  return make ? ek_ui_dock_alloc(ui, space) : -1;
}

static s32 ek_ui_dock_leaf_of(ek_ui_t *ui, u64 window) {
  for (u32 i = 0; i < EK_UI_DOCK_NODES; i++) {
    const ek_ui_dock_node_t *n = &ui->dock[i];
    if (!n->space || n->split) continue;
    for (u32 t = 0; t < n->tab_count; t++) {
      if (n->tabs[t] == window) return (s32)i;
    }
  }
  return -1;
}

// An emptied leaf goes: its parent takes the sibling's place.
static void ek_ui_dock_collapse(ek_ui_t *ui, u32 leaf) {
  ek_ui_dock_node_t *n = &ui->dock[leaf];
  if (!n->parent) return; // the root stays, empty
  u32 p = n->parent - 1u;
  ek_ui_dock_node_t *parent = &ui->dock[p];
  u32 sib = parent->child[0] - 1u == leaf ? parent->child[1] - 1u : parent->child[0] - 1u;
  ek_ui_dock_node_t keep = ui->dock[sib];
  keep.parent = parent->parent;
  keep.space = parent->space;
  *parent = keep;
  for (u32 c = 0; c < 2; c++) {
    if (parent->split && parent->child[c]) ui->dock[parent->child[c] - 1u].parent = (u16)(p + 1u);
  }
  ui->dock[sib] = (ek_ui_dock_node_t){0};
  ui->dock[leaf] = (ek_ui_dock_node_t){0};
}

static void ek_ui_dock_remove(ek_ui_t *ui, u64 window) {
  s32 l = ek_ui_dock_leaf_of(ui, window);
  if (l < 0) return;
  ek_ui_dock_node_t *n = &ui->dock[l];
  u32 j = 0;
  for (u32 t = 0; t < n->tab_count; t++) {
    if (n->tabs[t] != window) n->tabs[j++] = n->tabs[t];
  }
  n->tab_count = j;
  if (n->active == window) n->active = j ? n->tabs[0] : 0u;
  if (!j) ek_ui_dock_collapse(ui, (u32)l);
}

// A window into node: as a tab (centre: at index, -1 the end; moved when it
// already is one of the leaf's tabs), or a new panel splitting node on a side
// (ratio: its share). It goes in first and leaves everywhere else after:
// removing it first could fold the tree and move the very node aimed at. The
// new place is marked, and the mark moves with it if a fold moves it.
static void ek_ui_dock_place(ek_ui_t *ui, u64 window, u32 node, ek_ui_dock_side_t side, f32 ratio, s32 index, bool activate) {
  ek_ui_dock_node_t *n = &ui->dock[node];
  if (!n->space) return;
  u64 space = n->space;
  s32 fresh;
  if (!n->split && (side == EK_UI_DOCK_CENTER || !n->tab_count)) {
    s32 cur = -1;
    for (u32 t = 0; t < n->tab_count; t++) {
      if (n->tabs[t] == window) cur = (s32)t;
    }
    if (cur >= 0) {
      for (u32 t = (u32)cur; t + 1u < n->tab_count; t++) n->tabs[t] = n->tabs[t + 1u];
      n->tab_count--;
      if (index > cur) index--;
    } else if (n->tab_count >= EK_UI_DOCK_TABS) {
      return;
    }
    u32 at = index < 0 ? n->tab_count : EK_MIN((u32)index, n->tab_count);
    for (u32 t = n->tab_count; t > at; t--) n->tabs[t] = n->tabs[t - 1u];
    n->tabs[at] = window;
    n->tab_count++;
    if (activate || !n->active) n->active = window;
    fresh = (s32)node;
  } else {
    if (!n->split && n->tab_count == 1 && n->tabs[0] == window) return; // beside itself: nowhere new
    s32 a = ek_ui_dock_alloc(ui, space), b = ek_ui_dock_alloc(ui, space);
    if (a < 0 || b < 0) {
      if (a >= 0) ui->dock[a] = (ek_ui_dock_node_t){0};
      return;
    }
    n = &ui->dock[node];
    ek_ui_dock_node_t old = *n;
    ui->dock[a] = old;
    ui->dock[a].parent = (u16)(node + 1u);
    for (u32 c = 0; c < 2; c++) {
      if (old.split && old.child[c]) ui->dock[old.child[c] - 1u].parent = (u16)(a + 1);
    }
    ui->dock[b] = (ek_ui_dock_node_t){ .space = space, .parent = (u16)(node + 1u), .ratio = 0.5f, .tab_count = 1, .active = window };
    ui->dock[b].tabs[0] = window;
    bool first = side == EK_UI_DOCK_LEFT || side == EK_UI_DOCK_TOP;
    f32 r = EK_CLAMP(ratio > 0.0f ? ratio : 0.5f, 0.05f, 0.95f);
    // It opens from nothing (the new panel's rect grows from a sliver at its neighbour's edge).
    *n = (ek_ui_dock_node_t){ .space = space, .parent = old.parent, .split = (side == EK_UI_DOCK_LEFT || side == EK_UI_DOCK_RIGHT) ? 1 : 2,
                              .ratio = first ? r : 1.0f - r, .rect = old.rect, .shown = first ? 0.0f : 1.0f,
                              .shown_set = ui->frame_index > 5u };
    n->child[0] = (u16)((first ? b : a) + 1);
    n->child[1] = (u16)((first ? a : b) + 1);
    fresh = b;
  }
  ui->dock[fresh].fresh = true;
  for (;;) {
    s32 other = -1;
    for (u32 i = 0; i < EK_UI_DOCK_NODES && other < 0; i++) {
      const ek_ui_dock_node_t *o = &ui->dock[i];
      if (!o->space || o->split || o->fresh) continue;
      for (u32 t = 0; t < o->tab_count; t++) {
        if (o->tabs[t] == window) other = (s32)i;
      }
    }
    if (other < 0) break;
    ek_ui_dock_node_t *o = &ui->dock[other];
    u32 j = 0;
    for (u32 t = 0; t < o->tab_count; t++) {
      if (o->tabs[t] != window) o->tabs[j++] = o->tabs[t];
    }
    o->tab_count = j;
    if (o->active == window) o->active = j ? o->tabs[0] : 0u;
    if (!j) ek_ui_dock_collapse(ui, (u32)other);
  }
  for (u32 i = 0; i < EK_UI_DOCK_NODES; i++) ui->dock[i].fresh = false;
}

static void ek_ui_dock_insert(ek_ui_t *ui, u64 window, u32 node, ek_ui_dock_side_t side, f32 ratio, bool activate) {
  ek_ui_dock_place(ui, window, node, side, ratio, -1, activate);
}

bool ek_ui_dockspace_empty(ek_ui_t *ui, sp_str_t key) {
  s32 r = ek_ui_dock_root(ui, ek_ui_key_global(key).v, false);
  return r < 0 || (!ui->dock[r].split && !ui->dock[r].tab_count);
}

void ek_ui_dock_window(ek_ui_t *ui, sp_str_t space, sp_str_t window, sp_str_t beside, ek_ui_dock_side_t side, f32 ratio) {
  s32 root = ek_ui_dock_root(ui, ek_ui_key_global(space).v, true);
  if (root < 0) return;
  u64 wk = ek_ui_key_global(window).v;
  s32 w = ek_ui_dock_window_find(ui, wk, true);
  if (w >= 0) ek_ui_dock_window_title(ui, w, window);
  s32 target = beside.len ? ek_ui_dock_leaf_of(ui, ek_ui_key_global(beside).v) : root;
  if (target < 0) target = root;
  // A tab can't go into a split (beside isn't docked, and the root is one): into its first panel.
  for (u32 depth = 0; side == EK_UI_DOCK_CENTER && ui->dock[target].split && depth < EK_UI_DOCK_NODES; depth++) {
    target = (s32)ui->dock[target].child[0] - 1;
  }
  ek_ui_dock_insert(ui, wk, (u32)target, side, ratio, false);
}

// A docked window's tab to the front of its panel, focused (a menu item that opens a panel).
bool ek_ui_window_show(ek_ui_t *ui, sp_str_t title) {
  u64 wk = ek_ui_key_global(title).v;
  s32 leaf = ek_ui_dock_leaf_of(ui, wk);
  if (leaf < 0) return false;
  ui->dock[leaf].active = wk;
  ui->dock_focus = wk;
  return true;
}

bool ek_ui_window_focused(ek_ui_t *ui, sp_str_t title) {
  u64 wk = ek_ui_key_global(title).v;
  if (ek_ui_dock_leaf_of(ui, wk) >= 0) return ui->dock_focus == wk;
  u32 b = ek_ui_find(ui, (ek_ui_key_t){ wk });
  return b && ui->boxes[b].raise && ui->boxes[b].raise == ui->top_raise;
}

// ---------------------------------------------------------------------------
// Tabs: a rounded top and a border all around
// (blue on the selected tab), apart by 0.4em; a new tab grows from nothing and
// its neighbours slide to make room; the selected tab of the focused panel
// grows by 2.5em for its menu button; the close button is always there.
// Lengths: an em is 0.75 of the font's size.

static f32 ek_ui_em(ek_ui_t *ui) {
  return ek_ui_theme(ui)->font_size * 0.75f;
}

static f32 ek_ui_tab_bar_h(ek_ui_t *ui) {
  return ek_floorf(3.0f * ek_ui_em(ui)); // 3em
}

// Scrolls sideways (the wheel too) when its tabs don't fit.
static ek_ui_box_desc_t ek_ui_tab_bar_desc(ek_ui_t *ui) {
  f32 em = ek_ui_em(ui);
  return (ek_ui_box_desc_t){ .width = EK_UI_GROW(), .height = EK_UI_FIXED(ek_ui_tab_bar_h(ui)),
                             .padding = { ek_floorf(0.5f * em), ek_floorf(0.5f * em), 1, 0 }, .gap = ek_floorf(0.4f * em),
                             .align_y = EK_UI_ALIGN_END, .scroll_x = true, .kind = EK_UI_KIND_TAB_BAR };
}

static bool ek_ui_drag_moved(ek_ui_t *ui) {
  f32 dx = ui->in.mouse.x - ui->press_pos.x, dy = ui->in.mouse.y - ui->press_pos.y;
  return dx * dx + dy * dy > 100.0f * ui->in.scale * ui->in.scale; // 10 pixels
}

// Small buttons on a tab or a title: a slot 2.5em wide, the pill
// inset half an em each side, the glyph about three quarters of a line;
// transparent until hovered. True when clicked; rect: the pill's (for menus).
static bool ek_ui_pill_button(ek_ui_t *ui, const char *name, ek_ui_icon_t icon, f32 height, ek_rect_t *rect) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  f32 em = ek_ui_em(ui), pill = ek_floorf(1.6f * em);
  f32 vy = EK_MAX(ek_floorf((height - pill) * 0.5f), 0.0f);
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(ek_floorf(2.5f * em)), .height = EK_UI_GROW(), .padding = { ek_floorf(0.45f * em), ek_floorf(0.45f * em), vy, vy } });
  ek_ui_box_t *b = ek_ui_box_begin(ui, sp_cstr_as_str(name), &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .height = EK_UI_GROW(), .radius = pill * 0.5f, .align_x = EK_UI_ALIGN_CENTER,
    .align_y = EK_UI_ALIGN_CENTER, .flags = EK_UI_CLICKABLE | EK_UI_HOT_EFFECTS | EK_UI_ACTIVE_EFFECTS, .kind = EK_UI_KIND_BUTTON });
  ek_ui_signal_t s = ek_ui_signal(ui, b);
  f32 lit = EK_MAX(b->hot, b->active);
  b->desc.background = ek_ui_alpha(t->hover, 0.09f * lit);
  b->desc.border = ek_ui_alpha(t->hover, 0.12f * lit);
  b->desc.border_width = lit > 0.01f ? 1.0f : 0.0f;
  f32 glyph = ek_floorf(em); // the cross is drawn in about 0.6 of its box
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(glyph), .height = EK_UI_FIXED(glyph), .icon = icon, .icon_t = 1,
    .icon_color = ek_ui_mix(t->text_weak, t->text, lit), .kind = EK_UI_KIND_ICON });
  ek_ui_box_end(ui);
  if (rect) *rect = b->rect;
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  return s.clicked;
}

typedef struct {
  bool active;   // the selected tab
  bool closable; // a close button
  bool menu;     // the selected tab of the focused panel: a menu button (it grows for it)
  bool hollow;   // being dragged elsewhere: an outline in its place
  ek_ui_icon_t icon;
  ek_ui_image_t image;
} ek_ui_tab_look_t;

typedef struct {
  ek_ui_signal_t sig;
  bool closed, menu;
  ek_rect_t menu_rect;
} ek_ui_tab_out_t;

// A tab: its box (the caller ends it), what happened on it.
static ek_ui_box_t *ek_ui_tab_build(ek_ui_t *ui, ek_ui_key_t key, sp_str_t title, ek_ui_tab_look_t look, ek_ui_tab_out_t *out) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  f32 em = ek_ui_em(ui), h = ek_ui_tab_bar_h(ui) - 1.0f;
  bool has_icon = look.icon != EK_UI_ICON_NONE || look.image.svg.v || look.image.texture.v;
  *out = (ek_ui_tab_out_t){0};
  // The width it wants (logical pixels): title + 1em + the buttons' slots.
  ek_ui_text_style_t st = ek_ui_text_resolve(ui, NULL);
  f32 text_w = ek_ui_measure(ui, title, st.font, st.size, 0.0f).x / ui->in.scale;
  f32 slot = ek_floorf(2.5f * em);
  // (and the 6 pixel gaps between its parts: icon, title, spacer, buttons)
  u32 parts = (has_icon ? 1u : 0u) + 1u + (look.closable || look.menu ? 1u : 0u) + (look.menu ? 1u : 0u) + (look.closable ? 1u : 0u);
  f32 want = ek_ceilf(0.5f * em + (has_icon ? 14.0f : 0.0f) + text_w + 6.0f * (f32)(parts - 1u) +
                      (look.closable ? slot : 0.5f * em) + (look.menu ? slot : 0.0f));
  want = EK_MIN(want, 20.0f * em);
  u32 last = ek_ui_find(ui, key);
  f32 hot = last ? ui->boxes[last].hot : 0.0f;
  ek_color_t border = look.active ? t->tab_border : ek_ui_mix(t->tab_inactive_border, t->text_weak, 0.45f * hot);
  ek_ui_box_t *tab = ek_ui_box_begin_key(ui, key, title, &(ek_ui_box_desc_t){
    .height = EK_UI_FIXED(h), .padding = { ek_floorf(0.5f * em), look.closable ? 0.0f : ek_floorf(0.5f * em), 0, 0 }, .gap = 6,
    .align_y = EK_UI_ALIGN_CENTER, .radii = { 0.6f * em, 0.6f * em, 0, 0 },
    .background = look.hollow ? (ek_color_t){0} : look.active ? t->tab : t->tab_inactive,
    .border = look.hollow ? ek_ui_alpha(t->hover, 0.12f) : border, .border_width = 1,
    .shadow = look.active && !look.hollow ? 6.0f : 0.0f, .clip = true,
    .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_HOT_EFFECTS | EK_UI_ANIMATE_X | (look.active ? EK_UI_SELECTED : 0u),
    .kind = EK_UI_KIND_TAB });
  // Grows from nothing when new (not in the UI's first frames), toward what it wants.
  if (tab->frames <= 1) tab->fvalue = ui->frame_index < 5u ? want : 0.0f;
  tab->fvalue += (want - tab->fvalue) * ui->rate_fast;
  if (ek_absf(want - tab->fvalue) < 0.5f) tab->fvalue = want;
  tab->desc.width = EK_UI_FIXED(ek_floorf(tab->fvalue) * ui->in.scale);
  out->sig = ek_ui_signal(ui, tab);
  if (look.hollow) return tab;
  if (has_icon) {
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(14), .height = EK_UI_FIXED(14), .icon = look.icon, .icon_t = 1, .image = look.image,
      .icon_color = look.active ? t->accent : ek_ui_mix(t->text_weak, t->text, hot), .kind = look.icon != EK_UI_ICON_NONE ? EK_UI_KIND_ICON : EK_UI_KIND_IMAGE });
    ek_ui_box_end(ui);
  }
  ek_ui_text_box(ui, (sp_str_t){0}, title, &(ek_ui_text_style_t){ .color = look.active ? t->text : ek_ui_mix(t->text_weak, t->text, hot) },
                 &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
  if (look.closable || look.menu) ek_ui_spacer(ui);
  if (look.menu) out->menu = ek_ui_pill_button(ui, "##menu", EK_UI_ICON_MENU, h, &out->menu_rect);
  if (look.closable) out->closed = ek_ui_pill_button(ui, "##close", EK_UI_ICON_CLOSE, h, NULL);
  return tab;
}

// ---------------------------------------------------------------------------
// Dockspaces

static void ek_ui_window_float_at(ek_ui_t *ui, u64 key, ek_vec2_t pos);

static ek_ui_size_t ek_ui_dock_size(f32 share, bool percent) {
  return percent ? EK_UI_PERCENT(share) : EK_UI_GROW();
}

static ek_ui_key_t ek_ui_dock_base(const ek_ui_dock_node_t *n, u32 i) {
  return (ek_ui_key_t){ n->space ^ ((u64)(i + 1u) * 0x9E3779B97F4A7C15ull) };
}

static bool ek_ui_dock_has(const ek_ui_dock_node_t *n, u64 window) {
  for (u32 t = 0; t < n->tab_count; t++) {
    if (n->tabs[t] == window) return true;
  }
  return false;
}

// A drop site: a tile (popping in) with a picture of where the
// window would go. icon: 0 the middle, 1-4 left, right, top, bottom, 5 between
// panels side by side, 6 between stacked ones.
static void ek_ui_dock_site(ek_ui_t *ui, ek_ui_key_t key, ek_rect_t r, u32 icon, bool on) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  f32 em = ek_ui_em(ui), k = 1.0f / ui->in.scale;
  f32 pad = ek_floorf(EK_MIN(0.5f * em, r.width * k * 0.12f));
  ek_ui_box_begin_key(ui, key, sp_str_lit("##site"), &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(r.width * k), .height = EK_UI_FIXED(r.height * k), .padding = EK_UI_PAD(pad),
    .flags = EK_UI_POP_IN, .kind = EK_UI_KIND_DROP_TARGET,
    .floating = { .kind = EK_UI_FLOAT_SCREEN, .offset = { r.x * k, r.y * k }, .z = EK_UI_POPUP_Z - 10 } });
  bool row = icon == 0 || icon == 1 || icon == 2 || icon == 5;
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .height = EK_UI_GROW(), .padding = EK_UI_PAD(ek_floorf(pad * 1.2f)), .gap = 4,
    .direction = row ? EK_UI_ROW : EK_UI_COLUMN, .radius = 0.5f * em,
    .background = on ? ek_ui_mix(t->floating_background, t->hover, 0.08f) : t->floating_background, .blur = t->blur,
    .border = on ? ek_ui_alpha(t->hover, 0.3f) : t->drop_site_border, .border_width = 1, .shadow = on ? 10.0f : 6.0f,
    .kind = EK_UI_KIND_DROP_TARGET });
  u32 panes = icon == 0 ? 1u : icon >= 5 ? 3u : 2u;
  for (u32 p = 0; p < panes; p++) {
    bool filled = icon == 0 || (icon >= 5 ? p == 1 : (p == 0) == (icon == 1 || icon == 3));
    bool thin = icon >= 5 && p == 1;
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = thin && row ? EK_UI_PERCENT(0.22f) : EK_UI_GROW(), .height = thin && !row ? EK_UI_PERCENT(0.22f) : EK_UI_GROW(),
      .radius = 2, .background = filled ? ek_ui_alpha(on ? t->accent : t->hover, on ? 0.6f : 0.14f) : (ek_color_t){0},
      .border = ek_ui_alpha(t->hover, on ? 0.35f : 0.2f), .border_width = 1 });
    ek_ui_box_end(ui);
  }
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
}

// The tag a dragged tab leaves the panels with: its icon and title at the
// mouse, and under them the window itself, live and small: the
// host redraws its panel's draw items into the preview box (ek_ui_engine.c).
static void ek_ui_dock_drag_tag(ek_ui_t *ui) {
  if (!ui->drag_docked || !ek_ui_drag_moved(ui) || ui->ghost_frame == ui->frame_index) return;
  ui->ghost_frame = ui->frame_index;
  s32 wi = ek_ui_dock_window_find(ui, ui->drag_window.v, false);
  if (wi < 0) return;
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  const ek_ui_dock_window_t *w = &ui->dock_windows[wi];
  f32 em = ek_ui_em(ui), px = ui->in.scale, k = 1.0f / px;
  ek_ui_box_begin_key(ui, ek_ui_key_global(sp_str_lit("##ek_drag_tag")), sp_str_lit("##drag_tag"), &(ek_ui_box_desc_t){
    .direction = EK_UI_COLUMN, .padding = EK_UI_PAD_XY(ek_floorf(0.6f * em), ek_floorf(0.5f * em)), .gap = ek_floorf(0.5f * em),
    .background = t->floating_background, .blur = t->blur, .border = t->tab_border, .border_width = 1, .radius = 0.6f * em, .shadow = 8,
    .flags = EK_UI_POP_IN | EK_UI_NO_HIT, .kind = EK_UI_KIND_TOOLTIP,
    .floating = { .kind = EK_UI_FLOAT_SCREEN, .offset = { ui->in.mouse.x * k + 14.0f, ui->in.mouse.y * k + 14.0f }, .z = EK_UI_TIP_Z } });
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .gap = 6, .align_y = EK_UI_ALIGN_CENTER });
  if (w->icon != EK_UI_ICON_NONE) {
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(14), .height = EK_UI_FIXED(14), .icon = w->icon, .icon_t = 1, .icon_color = t->accent, .kind = EK_UI_KIND_ICON });
    ek_ui_box_end(ui);
  }
  ek_ui_text_box(ui, (sp_str_t){0}, (sp_str_t){ w->title, w->title_len }, NULL, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
  ek_ui_box_end(ui);
  s32 leaf = ek_ui_dock_leaf_of(ui, ui->drag_window.v);
  ek_rect_t pr = leaf >= 0 ? ui->dock[leaf].panel_rect : (ek_rect_t){0};
  if (leaf >= 0 && ui->dock[leaf].active == ui->drag_window.v && pr.width >= 8.0f && pr.height >= 8.0f) {
    f32 s = EK_MIN(EK_MIN(260.0f * px / pr.width, 170.0f * px / pr.height), 1.0f);
    ek_ui_box_t *b = ek_ui_box_begin(ui, sp_str_lit("##preview"), &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(ek_floorf(pr.width * s * k)), .height = EK_UI_FIXED(ek_floorf(pr.height * s * k)),
      .background = t->background, .border = t->border, .border_width = 1, .clip = true, .kind = EK_UI_KIND_PANEL });
    ek_ui_box_end(ui);
    ui->preview_window = ui->drag_window.v;
    ui->preview_box = (u32)(b - ui->boxes);
  }
  ek_ui_box_end(ui);
}

// Where a dragged window would land, from last frame's rects, before the
// panels are built (their bars show the placeholder). Sites:
// on every boundary between panels and on the space's edges (a new panel
// there); over a panel's tab bar, the slot between tabs nearest the mouse (a
// tab there: also how tabs reorder); over a panel, its cross of five. Over a
// site, a soft preview of the area grows out of its centre, then morphs from
// target to target.
static void ek_ui_dock_targets(ek_ui_t *ui, u64 space) {
  ek_ui_dock_drag_tag(ui);
  if (!ui->drag_window.v || !ek_ui_drag_moved(ui)) return;
  s32 root = ek_ui_dock_root(ui, space, false);
  if (root < 0 || !ek_ui_inside(ui->dock[root].rect, ui->in.mouse)) return;
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  u64 dragged = ui->drag_window.v;
  f32 em = ek_ui_em(ui), px = ui->in.scale, k = 1.0f / px;
  f32 major = ek_ceilf(7.0f * em) * px, minor = ek_ceilf(4.0f * em) * px;
  ek_vec2_t m = ui->in.mouse;
  bool have = false, preview = false;
  ek_rect_t prev = {0};
  // Boundaries between panels: a new panel between them.
  for (u32 i = 0; i < EK_UI_DOCK_NODES; i++) {
    const ek_ui_dock_node_t *n = &ui->dock[i];
    if (n->space != space || !n->split) continue;
    ek_rect_t c0 = ui->dock[n->child[0] - 1u].rect, c1 = ui->dock[n->child[1] - 1u].rect, r = n->rect;
    bool across = n->split == 1;
    f32 ext = across ? r.height : r.width;
    f32 len = EK_MIN(major, ext * 0.4f), wid = EK_MIN(minor, len * 0.7f);
    ek_rect_t site;
    if (across) {
      f32 bx = 0.5f * (c0.x + c0.width + c1.x);
      site = (ek_rect_t){ ek_floorf(bx - wid * 0.5f), ek_floorf(r.y + r.height * 0.5f - len * 0.5f), wid, len };
    } else {
      f32 by = 0.5f * (c0.y + c0.height + c1.y);
      site = (ek_rect_t){ ek_floorf(r.x + r.width * 0.5f - len * 0.5f), ek_floorf(by - wid * 0.5f), len, wid };
    }
    bool on = !have && ek_ui_inside(site, m);
    ek_ui_dock_site(ui, ek_ui_key_mix(ek_ui_dock_base(n, i), "##between"), site, across ? 5u : 6u, on);
    if (on) {
      have = preview = true;
      ui->drop_node = (s32)(n->child[1] - 1u);
      ui->drop_side = across ? EK_UI_DOCK_LEFT : EK_UI_DOCK_TOP;
      ui->drop_ratio = 0.34f;
      f32 band = wid + 2.0f * wid;
      prev = across ? (ek_rect_t){ site.x + site.width * 0.5f - band * 0.5f, r.y, band, r.height }
                    : (ek_rect_t){ r.x, site.y + site.height * 0.5f - band * 0.5f, r.width, band };
    }
  }
  // The space's edges: a new panel along a whole side.
  if (ui->dock[root].split) {
    ek_rect_t r = ui->dock[root].rect;
    f32 len = EK_MIN(major, EK_MIN(r.width, r.height) * 0.4f), wid = EK_MIN(minor, len * 0.7f), in = 4.0f * px;
    const ek_rect_t edges[4] = {
      { r.x + in, ek_floorf(r.y + r.height * 0.5f - len * 0.5f), wid, len },
      { r.x + r.width - in - wid, ek_floorf(r.y + r.height * 0.5f - len * 0.5f), wid, len },
      { ek_floorf(r.x + r.width * 0.5f - len * 0.5f), r.y + ek_ui_tab_bar_h(ui) * px + in, len, wid }, // under the tab bars
      { ek_floorf(r.x + r.width * 0.5f - len * 0.5f), r.y + r.height - in - wid, len, wid },
    };
    const char *names[4] = { "##edge_l", "##edge_r", "##edge_t", "##edge_b" };
    for (u32 e = 0; e < 4; e++) {
      bool on = !have && ek_ui_inside(edges[e], m);
      ek_ui_dock_site(ui, ek_ui_key_mix((ek_ui_key_t){ space }, names[e]), edges[e], e + 1u, on);
      if (!on) continue;
      have = preview = true;
      ui->drop_node = root;
      ui->drop_side = (ek_ui_dock_side_t)(e + 1u);
      ui->drop_ratio = 0.25f;
      prev = r;
      if (e == 0) prev.width *= 0.25f;
      if (e == 1) prev.x += prev.width * 0.75f, prev.width *= 0.25f;
      if (e == 2) prev.height *= 0.25f;
      if (e == 3) prev.y += prev.height * 0.75f, prev.height *= 0.25f;
    }
  }
  // The panel under the mouse: its tab bar, or its cross.
  for (u32 i = 0; i < EK_UI_DOCK_NODES; i++) {
    ek_ui_dock_node_t *n = &ui->dock[i];
    if (n->space != space || n->split || !ek_ui_inside(n->rect, m)) continue;
    bool own = ek_ui_dock_has(n, dragged);
    ek_rect_t bar = n->bar_rect;
    if (!have && n->tab_count && (ek_ui_inside(bar, m) || (m.y < n->panel_rect.y && m.y >= n->rect.y))) {
      // Slots: before the first tab, after each (by their widths, not where they slid to).
      u32 bb = ek_ui_find(ui, ek_ui_key_mix(ek_ui_dock_base(n, i), "##tabs"));
      f32 x = bar.x + ek_floorf(0.5f * em) * px - (bb ? ui->boxes[bb].scroll.x : 0.0f), gap = ek_floorf(0.4f * em) * px;
      u32 best = 0;
      f32 best_d = ek_absf(m.x - x);
      for (u32 j = 0; j < n->tab_count; j++) {
        u32 tb = ek_ui_find(ui, (ek_ui_key_t){ n->tabs[j] ^ 0x7ab5ull });
        x += (tb ? ui->boxes[tb].fvalue : 0.0f) * px + gap;
        if (ek_absf(m.x - x) < best_d) best_d = ek_absf(m.x - x), best = j + 1u;
      }
      s32 cur = -1;
      for (u32 j = 0; j < n->tab_count; j++) {
        if (n->tabs[j] == dragged) cur = (s32)j;
      }
      have = true;
      if (cur >= 0 && (best == (u32)cur || best == (u32)cur + 1u)) {
        ui->drop_cancel = true; // where it already is
      } else {
        ui->drop_node = (s32)i;
        ui->drop_side = EK_UI_DOCK_CENTER;
        ui->drop_index = (s32)best;
        ui->drop_tab_leaf = (s32)i;
      }
    }
    if (have || !ek_ui_inside(n->panel_rect, m)) break;
    ek_rect_t r = n->panel_rect;
    f32 d = ek_floorf(EK_CLAMP(EK_MIN(r.width, r.height) * 0.25f, ek_ceilf(3.0f * em) * px, ek_ceilf(7.0f * em) * px));
    f32 cx = ek_floorf(r.x + r.width * 0.5f), cy = ek_floorf(r.y + r.height * 0.5f);
    const f32 off[5][2] = { { 0, 0 }, { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };
    const char *names[5] = { "##site_c", "##site_l", "##site_r", "##site_t", "##site_b" };
    for (u32 j = 0; j < 5; j++) {
      ek_rect_t sq = { cx + off[j][0] * d - d * 0.5f, cy + off[j][1] * d - d * 0.5f, d, d };
      bool on = !have && ek_ui_inside(sq, m);
      ek_ui_dock_site(ui, ek_ui_key_mix(ek_ui_dock_base(n, i), names[j]), sq, j, on);
      if (!on) continue;
      have = true;
      if (own && (j == 0 || n->tab_count == 1)) { // onto itself: nothing changes
        ui->drop_cancel = true;
        continue;
      }
      preview = true;
      ui->drop_node = (s32)i;
      ui->drop_side = (ek_ui_dock_side_t)j;
      ui->drop_ratio = 0.5f;
      prev = r;
      if (j == 1) prev.width *= 0.5f;
      if (j == 2) prev.x += prev.width * 0.5f, prev.width *= 0.5f;
      if (j == 3) prev.height *= 0.5f;
      if (j == 4) prev.y += prev.height * 0.5f, prev.height *= 0.5f;
    }
    break;
  }
  if (!preview) return;
  // The preview: inset 2em, rounded 2em, its edges easing (out of its centre when it first shows).
  f32 inset = EK_MIN(ek_floorf(1.5f * em) * px, EK_MIN(prev.width, prev.height) * 0.2f);
  f32 to[4] = { prev.x + inset, prev.y + inset, prev.x + prev.width - inset, prev.y + prev.height - inset };
  f32 *e = ui->drop_preview;
  if (ui->drop_preview_frame + 2u < ui->frame_index) {
    e[0] = e[2] = 0.5f * (to[0] + to[2]);
    e[1] = e[3] = 0.5f * (to[1] + to[3]);
  }
  for (u32 j = 0; j < 4; j++) {
    e[j] += (to[j] - e[j]) * ui->rate_fast;
    if (ek_absf(to[j] - e[j]) < 0.5f) e[j] = to[j];
  }
  ui->drop_preview_frame = ui->frame_index;
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED((e[2] - e[0]) * k), .height = EK_UI_FIXED((e[3] - e[1]) * k),
    .background = ek_ui_alpha(t->accent, 0.12f), .border = ek_ui_alpha(t->accent, 0.55f), .border_width = 1,
    .radius = EK_MIN(1.5f * em, 0.25f * EK_MIN(e[2] - e[0], e[3] - e[1]) * k), .flags = EK_UI_NO_HIT,
    .kind = EK_UI_KIND_DROP_TARGET,
    .floating = { .kind = EK_UI_FLOAT_SCREEN, .offset = { e[0] * k, e[1] * k }, .z = EK_UI_POPUP_Z - 20 } });
  ek_ui_box_end(ui);
}

// The panel holding the focus (a press inside it, its tab), or the first.
static bool ek_ui_dock_focused(ek_ui_t *ui, const ek_ui_dock_node_t *n) {
  return ui->dock_focus && ek_ui_dock_has(n, ui->dock_focus);
}

static void ek_ui_dock_node_build(ek_ui_t *ui, u64 space, u32 i, ek_ui_size_t w, ek_ui_size_t h, u32 depth) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_dock_node_t *n = &ui->dock[i];
  ek_ui_key_t base = ek_ui_dock_base(n, i);
  if (n->split && depth < 16u) {
    bool across = n->split == 1;
    if (!n->shown_set) n->shown = n->ratio, n->shown_set = true;
    n->shown += (n->ratio - n->shown) * ui->rate_fast;
    if (ek_absf(n->ratio - n->shown) < 0.001f) n->shown = n->ratio;
    f32 share = n->shown;
    ek_ui_box_t *box = ek_ui_box_begin_key(ui, ek_ui_key_mix(base, "##split"), sp_str_lit("##split"), &(ek_ui_box_desc_t){
      .width = w, .height = h, .direction = across ? EK_UI_ROW : EK_UI_COLUMN });
    u32 c0 = n->child[0] - 1u, c1 = n->child[1] - 1u;
    ek_ui_dock_node_build(ui, space, c0, across ? ek_ui_dock_size(share, true) : EK_UI_GROW(),
                          across ? EK_UI_GROW() : ek_ui_dock_size(share, true), depth + 1u);
    // Splitters: an invisible strip in the gutter; a double click evens the two sides.
    // 4 pixels of gutter; the grip that takes the mouse is wider (2/3 of a line).
    ek_ui_box_t *line = ek_ui_box_begin_key(ui, ek_ui_key_mix(base, "##splitter"), sp_str_lit("##splitter"), &(ek_ui_box_desc_t){
      .width = across ? EK_UI_FIXED(4) : EK_UI_GROW(), .height = across ? EK_UI_GROW() : EK_UI_FIXED(4), .kind = EK_UI_KIND_SPLITTER });
    ek_ui_box_t *sp = ek_ui_box_begin(ui, sp_str_lit("##grip"), &(ek_ui_box_desc_t){
      .width = across ? EK_UI_FIXED(10) : EK_UI_PERCENT(1), .height = across ? EK_UI_PERCENT(1) : EK_UI_FIXED(10),
      .flags = EK_UI_CLICKABLE, .kind = EK_UI_KIND_SPLITTER, .cursor = across ? EK_CURSOR_RESIZE_EW : EK_CURSOR_RESIZE_NS,
      .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_CENTER, .to = EK_UI_CENTER } });
    ek_ui_signal_t s = ek_ui_signal(ui, sp);
    ek_ui_box_end(ui);
    line->desc.background = ek_ui_alpha(t->accent, 0.5f * sp->active);
    f32 total = across ? box->rect.width : box->rect.height;
    if (s.down && total > 0.0f) {
      n->ratio = EK_CLAMP(n->ratio + (across ? s.drag.x : s.drag.y) / total, 0.04f, 0.96f);
      n->shown = n->ratio; // the hand moves it: no easing
    }
    if (s.double_clicked) n->ratio = 0.5f;
    ek_ui_box_end(ui);
    // Both sides a share (not "the rest", which starts from what its content
    // would like and then takes room back from the first).
    ek_ui_dock_node_build(ui, space, c1, across ? ek_ui_dock_size(1.0f - share, true) : EK_UI_GROW(),
                          across ? EK_UI_GROW() : ek_ui_dock_size(1.0f - share, true), depth + 1u);
    ek_ui_box_end(ui);
    return;
  }
  // A leaf: its tabs, then the active window's content in a bordered panel.
  bool focused = ek_ui_dock_focused(ui, n);
  ek_ui_box_begin_key(ui, ek_ui_key_mix(base, "##leaf"), sp_str_lit("##leaf"), &(ek_ui_box_desc_t){
    .width = w, .height = h, .direction = EK_UI_COLUMN, .clip = true, .kind = EK_UI_KIND_DOCK });
  if (n->tab_count) {
    ek_ui_box_desc_t bar_desc = ek_ui_tab_bar_desc(ui);
    ek_ui_box_t *bar = ek_ui_box_begin_key(ui, ek_ui_key_mix(base, "##tabs"), sp_str_lit("##tabs"), &bar_desc);
    for (u32 j = 0; j <= n->tab_count; j++) {
      // Where a dragged tab would go: an outline 4em wide, growing open.
      if (ui->drop_tab_leaf == (s32)i && ui->drop_index == (s32)j) {
        f32 em = ek_ui_em(ui);
        ek_ui_box_t *ph = ek_ui_box_begin_key(ui, ek_ui_key_global(sp_str_lit("##ek_tab_slot")), sp_str_lit("##slot"), &(ek_ui_box_desc_t){
          .height = EK_UI_FIXED(ek_ui_tab_bar_h(ui) - 1.0f), .radii = { 0.6f * em, 0.6f * em, 0, 0 },
          .background = ek_ui_alpha(t->accent, 0.12f), .border = ek_ui_alpha(t->accent, 0.6f), .border_width = 1,
          .flags = EK_UI_ANIMATE_X | EK_UI_NO_HIT, .kind = EK_UI_KIND_TAB });
        if (ph->frames <= 1) ph->fvalue = 0.0f;
        ph->fvalue += (4.0f * em - ph->fvalue) * ui->rate_fast;
        ph->desc.width = EK_UI_FIXED(ek_floorf(ph->fvalue) * ui->in.scale);
        ek_ui_box_end(ui);
      }
      if (j == n->tab_count) break;
      u64 wk = n->tabs[j];
      s32 wi = ek_ui_dock_window_find(ui, wk, false);
      sp_str_t title = wi >= 0 ? (sp_str_t){ ui->dock_windows[wi].title, ui->dock_windows[wi].title_len } : sp_str_lit("?");
      bool active = n->active == wk;
      ek_ui_tab_out_t o;
      ek_ui_tab_build(ui, (ek_ui_key_t){ wk ^ 0x7ab5ull }, title, (ek_ui_tab_look_t){
        .active = active, .closable = wi >= 0 && ui->dock_windows[wi].closable, .menu = active && focused && wi >= 0,
        .hollow = ui->drag_docked && ui->drag_window.v == wk && ek_ui_drag_moved(ui),
        .icon = wi >= 0 ? ui->dock_windows[wi].icon : EK_UI_ICON_NONE }, &o);
      if (o.closed) ui->dock_windows[wi].close = true;
      if (o.sig.pressed) {
        n->active = wk;
        ui->dock_focus = wk;
      }
      if (o.menu) {
        ui->tab_menu_window = wk;
        ui->tab_menu_space = space;
        ek_ui_popup_open(ui, sp_str_lit("##ek_tab_menu"), &(ek_ui_popup_t){ .anchor = o.menu_rect });
      }
      // Dragged 10 pixels: it stays here (an outline) until it is dropped somewhere.
      if (o.sig.down && !ui->drag_window.v && wi >= 0 && ek_ui_drag_moved(ui)) {
        ui->drag_window = (ek_ui_key_t){ wk };
        ui->drag_docked = true;
        ui->drag_grab = (ek_vec2_t){ 40.0f * ui->in.scale, 12.0f * ui->in.scale };
      }
      ek_ui_box_end(ui);
    }
    // A newly selected tab scrolls into view.
    if (n->active != n->last_active) {
      u32 tb = ek_ui_find(ui, (ek_ui_key_t){ n->active ^ 0x7ab5ull });
      if (tb && bar->rect.width > 0.0f) {
        ek_rect_t r = ui->boxes[tb].rect;
        f32 lo = bar->rect.x, hi = bar->rect.x + bar->rect.width;
        if (r.x < lo) bar->scroll_target.x -= lo - r.x + 8.0f;
        else if (r.x + r.width > hi) bar->scroll_target.x += r.x + r.width - hi + 8.0f;
      }
      n->last_active = n->active;
    }
    ek_ui_box_end(ui);
  }
  ek_ui_box_t *content = ek_ui_box_begin_key(ui, ek_ui_key_mix(base, "##content"), sp_str_lit("##content"), &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN, .clip = true, .background = t->background,
    .border = focused ? ek_ui_alpha(t->focus_border, 0.7f) : t->border, .border_width = 1, .padding = EK_UI_PAD(1) });
  n = &ui->dock[i];
  if (!n->tab_count) {
    content->desc.align_x = content->desc.align_y = EK_UI_ALIGN_CENTER;
    ek_ui_text_box(ui, (sp_str_t){0}, sp_str_lit("Drag a window's title here"),
                   &(ek_ui_text_style_t){ .color = t->text_weak }, NULL);
  }
  n->content = (u32)(content - ui->boxes);
  n->content_frame = ui->frame_index;
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
}

void ek_ui_dockspace(ek_ui_t *ui, sp_str_t key, const ek_ui_box_desc_t *desc) {
  u64 space = ek_ui_key_global(key).v;
  s32 root = ek_ui_dock_root(ui, space, true);
  ek_ui_box_desc_t d = desc ? *desc : (ek_ui_box_desc_t){ .width = EK_UI_GROW(), .height = EK_UI_GROW() };
  d.direction = EK_UI_COLUMN;
  if (!d.kind) d.kind = EK_UI_KIND_DOCK;
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  if (!d.background.a) d.background = ek_ui_mix(t->background, EK_COLOR(0, 0, 0, 255), 0.25f); // the gutters
  if (d.padding.left + d.padding.right + d.padding.top + d.padding.bottom == 0.0f) d.padding = EK_UI_PAD(2);
  // No panel focused yet (or its window went): the first with tabs.
  bool known = false;
  for (u32 i = 0; i < EK_UI_DOCK_NODES && ui->dock_focus; i++) {
    if (ui->dock[i].space && !ui->dock[i].split && ek_ui_dock_has(&ui->dock[i], ui->dock_focus)) known = true;
  }
  for (u32 i = 0; i < EK_UI_DOCK_NODES && !known; i++) {
    if (ui->dock[i].space == space && !ui->dock[i].split && ui->dock[i].tab_count) {
      ui->dock_focus = ui->dock[i].active;
      known = true;
    }
  }
  ek_ui_box_begin_key(ui, (ek_ui_key_t){ space }, key, &d);
  if (root >= 0) {
    ek_ui_dock_targets(ui, space);
    ek_ui_dock_node_build(ui, space, (u32)root, EK_UI_GROW(), EK_UI_GROW(), 0);
  }
  ek_ui_box_end(ui);
  // A selected tab's menu: built by the dockspace holding the tab (one popup, however many dockspaces).
  s32 menu_leaf = ek_ui_dock_leaf_of(ui, ui->tab_menu_window);
  u64 menu_space = menu_leaf >= 0 ? ui->dock[menu_leaf].space : ui->tab_menu_space;
  if (menu_space == space && ek_ui_popup_begin(ui, sp_str_lit("##ek_tab_menu"))) {
    u64 wk = ui->tab_menu_window;
    s32 wi = ek_ui_dock_window_find(ui, wk, false);
    s32 leaf = menu_leaf;
    if (ek_ui_menu_item(ui, sp_str_lit("Float"), &(ek_ui_menu_item_t){ .icon = EK_UI_ICON_SQUARE }) && leaf >= 0) {
      ek_rect_t r = ui->dock[leaf].panel_rect;
      ek_ui_dock_remove(ui, wk);
      ek_ui_window_float_at(ui, wk, (ek_vec2_t){ (r.x + 24.0f) / ui->in.scale, (r.y + 24.0f) / ui->in.scale });
    }
    bool closable = wi >= 0 && ui->dock_windows[wi].closable;
    if (ek_ui_menu_item(ui, sp_str_lit("Close"), &(ek_ui_menu_item_t){ .icon = EK_UI_ICON_CLOSE, .disabled = !closable }) && closable) {
      ui->dock_windows[wi].close = true;
    }
    if (ek_ui_menu_item(ui, sp_str_lit("Close the others"), NULL) && leaf >= 0) {
      const ek_ui_dock_node_t *n = &ui->dock[leaf];
      for (u32 j = 0; j < n->tab_count; j++) {
        s32 o = ek_ui_dock_window_find(ui, n->tabs[j], false);
        if (n->tabs[j] != wk && o >= 0 && ui->dock_windows[o].closable) ui->dock_windows[o].close = true;
      }
    }
    ek_ui_popup_end(ui);
  }
}

// A window out of the dock, floating at pos (logical pixels): its box takes
// it now, or its first build does.
static void ek_ui_window_float_at(ek_ui_t *ui, u64 key, ek_vec2_t pos) {
  u32 b = ek_ui_find(ui, (ek_ui_key_t){ key });
  if (b && ui->boxes[b].placed) {
    ui->boxes[b].pos = pos;
    ui->boxes[b].open_set = true;
    ui->boxes[b].open = true;
    return;
  }
  for (u32 i = 0; i < ui->restore_count; i++) {
    if (ui->restore[i].key == key) ui->restore[i] = ui->restore[--ui->restore_count];
  }
  if (ui->restore_count < EK_UI_DOCK_WINDOWS) {
    ui->restore[ui->restore_count++] = (ek_ui_window_restore_t){ .key = key, .pos = pos, .placed = true, .open = true };
  }
}

// Frame end: nodes learn their rects; a press focuses its panel; a dragged
// window lands (a docked tab let go nowhere floats there); forgotten windows'
// tabs go.
static void ek_ui_dock_frame_end(ek_ui_t *ui) {
  for (u32 i = 0; i < EK_UI_DOCK_NODES; i++) {
    ek_ui_dock_node_t *n = &ui->dock[i];
    if (!n->space) continue;
    ek_ui_key_t base = ek_ui_dock_base(n, i);
    u32 b = ek_ui_find(ui, ek_ui_key_mix(base, n->split ? "##split" : "##leaf"));
    if (b && ui->boxes[b].last_frame == ui->frame_index) n->rect = ui->boxes[b].rect;
    if (n->split) continue;
    u32 c = ek_ui_find(ui, ek_ui_key_mix(base, "##content")), t = ek_ui_find(ui, ek_ui_key_mix(base, "##tabs"));
    if (c && ui->boxes[c].last_frame == ui->frame_index) n->panel_rect = ui->boxes[c].rect;
    n->bar_rect = t && ui->boxes[t].last_frame == ui->frame_index ? ui->boxes[t].rect : (ek_rect_t){ n->rect.x, n->rect.y, n->rect.width, 0 };
    // The root covers the whole space: its rect is the dockspace's.
    if (!n->parent) {
      u32 sb = ek_ui_find(ui, (ek_ui_key_t){ n->space });
      if (sb) n->rect = ui->boxes[sb].rect;
    }
  }
  // A press inside a panel focuses it (the others are shaded).
  if (ui->in.mouse_pressed[0] && ui->press_box.v) {
    for (u32 p = ek_ui_find(ui, ui->press_box); p; p = ui->boxes[p].parent) {
      if (ui->boxes[p].desc.kind != EK_UI_KIND_DOCK) continue;
      for (u32 i = 0; i < EK_UI_DOCK_NODES; i++) {
        const ek_ui_dock_node_t *n = &ui->dock[i];
        if (n->space && !n->split && n->tab_count && ui->boxes[p].key.v == ek_ui_key_mix(ek_ui_dock_base(n, i), "##leaf").v) {
          ui->dock_focus = n->active;
        }
      }
      break;
    }
  }
  if (ui->drag_window.v && ui->in.mouse_released[0] && ek_ui_drag_moved(ui)) {
    u64 w = ui->drag_window.v;
    if (ui->drop_node >= 0) {
      ek_ui_dock_place(ui, w, (u32)ui->drop_node, ui->drop_side, ui->drop_ratio, ui->drop_index, true);
      ui->dock_focus = w;
    } else if (ui->drag_docked && !ui->drop_cancel) {
      ek_ui_dock_remove(ui, w);
      f32 k = 1.0f / ui->in.scale;
      ek_ui_window_float_at(ui, w, (ek_vec2_t){ (ui->in.mouse.x - ui->drag_grab.x) * k, (ui->in.mouse.y - ui->drag_grab.y) * k });
    }
  }
  for (u32 i = 0; i < EK_UI_DOCK_NODES; i++) {
    ek_ui_dock_node_t *n = &ui->dock[i];
    if (!n->space || n->split) continue;
    for (u32 j = 0; j < n->tab_count; j++) {
      s32 w = ek_ui_dock_window_find(ui, n->tabs[j], false);
      if (w < 0 || ui->dock_windows[w].frame + 2u < ui->frame_index) { // not built for a while: gone
        ek_ui_dock_remove(ui, n->tabs[j]);
        break;
      }
    }
  }
}

// ---------------------------------------------------------------------------
// Saving the arrangement: one line per dock node and per known window.
//   ek_ui_windows 1
//   node <index> <space> <parent> <child0> <child1> <split> <ratio> <active> <tab count> <tabs...>
//   window <key> <placed> <x> <y> <sized> <w> <h> <open> <title (the rest of the line)>

sp_str_t ek_ui_windows_save(ek_ui_t *ui, ek_arena_t *arena) {
  u64 cap = 64u + EK_UI_DOCK_NODES * (24u * (EK_UI_DOCK_TABS + 10u)) + EK_UI_DOCK_WINDOWS * 220u;
  c8 *buf = EK_PUSH_ARRAY(arena, c8, cap);
  u64 n = 0;
  sp_str_r r = sp_fmt_buf(buf, cap, "ek_ui_windows 1\n");
  n += r.value.len;
  for (u32 i = 0; i < EK_UI_DOCK_NODES; i++) {
    const ek_ui_dock_node_t *d = &ui->dock[i];
    if (!d->space) continue;
    r = sp_fmt_buf(buf + n, cap - n, "node {} {} {} {} {} {} {:.4} {} {}", sp_fmt_uint(i), sp_fmt_uint(d->space), sp_fmt_uint(d->parent),
                   sp_fmt_uint(d->child[0]), sp_fmt_uint(d->child[1]), sp_fmt_uint(d->split), sp_fmt_float((f64)d->ratio),
                   sp_fmt_uint(d->active), sp_fmt_uint(d->tab_count));
    n += r.value.len;
    for (u32 j = 0; j < d->tab_count; j++) {
      r = sp_fmt_buf(buf + n, cap - n, " {}", sp_fmt_uint(d->tabs[j]));
      n += r.value.len;
    }
    buf[n++] = '\n';
  }
  for (u32 i = 0; i < EK_UI_DOCK_WINDOWS; i++) {
    const ek_ui_dock_window_t *w = &ui->dock_windows[i];
    if (!w->key || !w->title_len) continue;
    u32 b = ek_ui_find(ui, (ek_ui_key_t){ w->key });
    const ek_ui_box_t *box = b ? &ui->boxes[b] : NULL;
    bool placed = box && box->placed, sized = box && box->sized, open = !box || !box->open_set || box->open;
    sp_str_t title = { w->title, w->title_len };
    r = sp_fmt_buf(buf + n, cap - n, "window {} {} {:.1} {:.1} {} {:.1} {:.1} {} {}\n", sp_fmt_uint(w->key), sp_fmt_uint(placed),
                   sp_fmt_float(placed ? (f64)box->pos.x : 0.0), sp_fmt_float(placed ? (f64)box->pos.y : 0.0), sp_fmt_uint(sized),
                   sp_fmt_float(sized ? (f64)box->size.x : 0.0), sp_fmt_float(sized ? (f64)box->size.y : 0.0), sp_fmt_uint(open),
                   sp_fmt_str(title));
    n += r.value.len;
  }
  return (sp_str_t){ buf, (u32)n };
}

// A line's words, in place.
typedef struct {
  sp_str_t s;
  u32 at;
  bool bad;
} ek_ui_words_t;

static sp_str_t ek_ui_word(ek_ui_words_t *w) {
  while (w->at < w->s.len && w->s.data[w->at] == ' ') w->at++;
  u32 start = w->at;
  while (w->at < w->s.len && w->s.data[w->at] != ' ') w->at++;
  if (w->at == start) w->bad = true;
  return (sp_str_t){ w->s.data + start, w->at - start };
}

static u64 ek_ui_word_u64(ek_ui_words_t *w) {
  sp_str_t t = ek_ui_word(w);
  u64 v = 0;
  for (u32 i = 0; i < t.len; i++) {
    if (t.data[i] < '0' || t.data[i] > '9') w->bad = true;
    v = v * 10u + (u64)(t.data[i] - '0');
  }
  return v;
}

static f32 ek_ui_word_f32(ek_ui_words_t *w) {
  sp_str_t t = ek_ui_word(w);
  f64 v = 0.0, scale = 0.0;
  bool neg = t.len && t.data[0] == '-';
  for (u32 i = neg ? 1u : 0u; i < t.len; i++) {
    c8 c = t.data[i];
    if (c == '.' && scale == 0.0) scale = 1.0;
    else if (c >= '0' && c <= '9') {
      v = v * 10.0 + (f64)(c - '0');
      if (scale > 0.0) scale *= 10.0;
    } else w->bad = true;
  }
  if (scale > 0.0) v /= scale;
  return (f32)(neg ? -v : v);
}

bool ek_ui_windows_load(ek_ui_t *ui, sp_str_t text) {
  ek_temp_t scratch = ek_scratch_begin(NULL);
  ek_ui_dock_node_t *nodes = EK_PUSH_ARRAY(scratch.arena, ek_ui_dock_node_t, EK_UI_DOCK_NODES);
  ek_ui_dock_window_t *wins = EK_PUSH_ARRAY(scratch.arena, ek_ui_dock_window_t, EK_UI_DOCK_WINDOWS);
  ek_ui_window_restore_t *rest = EK_PUSH_ARRAY(scratch.arena, ek_ui_window_restore_t, EK_UI_DOCK_WINDOWS);
  u32 win_count = 0;
  bool ok = text.len > 15u && sp_str_equal((sp_str_t){ text.data, 15 }, sp_str_lit("ek_ui_windows 1"));
  for (u32 at = 0; ok && at < text.len;) {
    u32 end = at;
    while (end < text.len && text.data[end] != '\n') end++;
    ek_ui_words_t w = { { text.data + at, end - at }, 0, false };
    at = end + 1u;
    sp_str_t kind = ek_ui_word(&w);
    if (sp_str_equal(kind, sp_str_lit("node"))) {
      u64 i = ek_ui_word_u64(&w);
      if (i >= EK_UI_DOCK_NODES) {
        ok = false;
        EK_LOG(EK_LOG_WARN, "ui", "windows arrangement: not understood: \"{}\"", sp_fmt_str(w.s));
        break;
      }
      ek_ui_dock_node_t *d = &nodes[i];
      d->space = ek_ui_word_u64(&w);
      d->parent = (u16)ek_ui_word_u64(&w);
      d->child[0] = (u16)ek_ui_word_u64(&w);
      d->child[1] = (u16)ek_ui_word_u64(&w);
      d->split = (u8)ek_ui_word_u64(&w);
      f32 ratio = ek_ui_word_f32(&w); // (EK_CLAMP evaluates its argument more than once)
      d->ratio = EK_CLAMP(ratio, 0.05f, 0.95f);
      d->active = ek_ui_word_u64(&w);
      u64 tabs = ek_ui_word_u64(&w);
      if (tabs > EK_UI_DOCK_TABS || d->split > 2u || d->parent > EK_UI_DOCK_NODES || d->child[0] > EK_UI_DOCK_NODES ||
          d->child[1] > EK_UI_DOCK_NODES || (d->split && (!d->child[0] || !d->child[1]))) {
        ok = false;
        EK_LOG(EK_LOG_WARN, "ui", "windows arrangement: not understood: \"{}\"", sp_fmt_str(w.s));
        break;
      }
      d->tab_count = (u32)tabs;
      for (u32 j = 0; j < d->tab_count; j++) d->tabs[j] = ek_ui_word_u64(&w);
      d->rect = (ek_rect_t){0};
    } else if (sp_str_equal(kind, sp_str_lit("window"))) {
      if (win_count == EK_UI_DOCK_WINDOWS) continue;
      ek_ui_window_restore_t *r = &rest[win_count];
      ek_ui_dock_window_t *dw = &wins[win_count];
      r->key = dw->key = ek_ui_word_u64(&w);
      r->placed = ek_ui_word_u64(&w) != 0u;
      r->pos.x = ek_ui_word_f32(&w);
      r->pos.y = ek_ui_word_f32(&w);
      r->sized = ek_ui_word_u64(&w) != 0u;
      r->size.x = ek_ui_word_f32(&w);
      r->size.y = ek_ui_word_f32(&w);
      r->open = ek_ui_word_u64(&w) != 0u;
      while (w.at < w.s.len && w.s.data[w.at] == ' ') w.at++;
      sp_str_t title = { w.s.data + w.at, w.s.len - w.at };
      dw->title_len = EK_MIN(title.len, (u32)sizeof(dw->title) - 1u);
      EK_MEM_COPY(dw->title, title.data, dw->title_len);
      dw->frame = ui->frame_index; // known now: its tabs stay until it is built
      if (!dw->key) w.bad = true;
      win_count++;
    } else if (kind.len && !sp_str_equal(kind, sp_str_lit("ek_ui_windows"))) {
      w.bad = true;
    }
    if (w.bad && kind.len) ok = false;
    if (!ok) EK_LOG(EK_LOG_WARN, "ui", "windows arrangement: not understood: \"{}\"", sp_fmt_str(w.s));
  }
  if (ok) {
    EK_MEM_COPY(ui->dock, nodes, sizeof(ui->dock));
    EK_MEM_ZERO(ui->dock_windows, sizeof(ui->dock_windows));
    EK_MEM_COPY(ui->dock_windows, wins, sizeof(ek_ui_dock_window_t) * win_count);
    ui->restore_count = 0;
    for (u32 i = 0; i < win_count; i++) {
      const ek_ui_window_restore_t *r = &rest[i];
      if (!r->placed) continue;
      u32 bi = ek_ui_find(ui, (ek_ui_key_t){ r->key });
      if (bi && ui->boxes[bi].placed) { // already built (the read landed late): moved now
        ek_ui_box_t *box = &ui->boxes[bi];
        box->pos = r->pos;
        if (r->sized) box->size = r->size, box->sized = true;
        box->open_set = true;
        box->open = r->open;
      } else {
        ui->restore[ui->restore_count++] = *r; // taken by its first build
      }
    }
  }
  ek_temp_end(scratch);
  return ok;
}

// ---------------------------------------------------------------------------
// Windows

bool ek_ui_window_begin(ek_ui_t *ui, sp_str_t title, const ek_ui_window_t *desc) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_window_t d = desc ? *desc : (ek_ui_window_t){0};
  ek_ui_key_t key = ek_ui_key_global(title);
  EK_ASSERT(ui->window_depth < EK_UI_WINDOWS && "ui windows nested too deep");
  ek_ui_window_frame_t *wf = &ui->windows[EK_MIN(ui->window_depth, EK_UI_WINDOWS - 1u)];
  ui->window_depth++;
  wf->kind = 3;
  wf->leaf = -1;
  s32 reg = ek_ui_dock_window_find(ui, key.v, true);
  if (reg >= 0) {
    ek_ui_dock_window_t *r = &ui->dock_windows[reg];
    r->frame = ui->frame_index;
    r->icon = d.icon;
    r->closable = d.open != NULL;
    ek_ui_dock_window_title(ui, reg, title);
    if (r->close) {
      r->close = false;
      if (d.open) *d.open = false;
    }
  }
  if (d.open && !*d.open) {
    ek_ui_dock_remove(ui, key.v);
    return false;
  }
  f32 k = 1.0f / ui->in.scale;
  // Docked: the content goes into its leaf (while its tab is the active one).
  s32 leaf = ek_ui_dock_leaf_of(ui, key.v);
  if (leaf >= 0) {
    ek_ui_dock_node_t *n = &ui->dock[leaf];
    if (n->active != key.v || n->content_frame != ui->frame_index) return false;
    ek_ui_parent_push(ui, ek_ui_at(ui, n->content));
    wf->leaf = leaf;
    ek_ui_scroll_begin_key(ui, ek_ui_key_mix(key, "##docked"), title, &(ek_ui_box_desc_t){
      .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN, .padding = EK_UI_PAD(d.no_padding ? 0.0f : t->padding),
      .gap = d.no_padding ? 0.0f : t->gap, .scroll_y = !d.no_scroll, .clip = true });
    wf->kind = 2;
    return true;
  }
  // Floating.
  u32 found = ek_ui_find(ui, key);
  ek_ui_box_t *prev = found ? ek_ui_at(ui, found) : NULL;
  for (u32 i = 0; i < ui->restore_count && (!prev || !prev->placed); i++) { // a loaded arrangement: its place
    ek_ui_window_restore_t *r = &ui->restore[i];
    if (r->key != key.v) continue;
    d.pos = r->pos;
    if (r->sized) d.width = r->size.x, d.height = r->size.y;
    ui->restore_open = r->open ? 1 : 2;
    *r = ui->restore[--ui->restore_count];
    break;
  }
  ek_vec2_t pos = prev && prev->placed ? prev->pos : d.pos;
  ek_vec2_t size = prev && prev->sized ? prev->size : (ek_vec2_t){ d.width, d.height };
  bool dragged = ui->drag_window.v == key.v;
  if (dragged) pos = (ek_vec2_t){ (ui->in.mouse.x - ui->drag_grab.x) * k, (ui->in.mouse.y - ui->drag_grab.y) * k };
  s32 raise = prev ? prev->raise : 0;
  bool open = prev && prev->open_set ? prev->open : ui->restore_open != 2;
  ui->restore_open = 0;
  // Never past the screen: at most its width, and down to its bottom edge from where it is (the content scrolls).
  const f32 edge = 8.0f;
  f32 room_w = EK_MAX(ui->in.size.x * k - 2.0f * edge, 120.0f);
  f32 room_h = EK_MAX(ui->in.size.y * k - EK_MAX(pos.y, 0.0f) - edge, 80.0f);
  ek_ui_size_t width = size.x > 0.0f ? EK_UI_FIXED(size.x) : EK_UI_FIT(.min = EK_MIN(120.0f, room_w));
  ek_ui_size_t height = size.y > 0.0f && open ? EK_UI_FIXED(size.y) : EK_UI_FIT();
  width.max = room_w;
  height.max = room_h;
  ek_ui_box_t *w = ek_ui_box_begin_key(ui, key, title, &(ek_ui_box_desc_t){
    .width = width, .height = height,
    .direction = EK_UI_COLUMN, .radius = t->window_radius, .background = t->background, .border = t->border,
    .border_width = t->border_width, .shadow = t->shadow_size, .clip = true, .kind = EK_UI_KIND_WINDOW, .flags = EK_UI_POP_IN,
    .floating = { .kind = EK_UI_FLOAT_SCREEN, .offset = pos, .z = EK_UI_WINDOW_Z + d.z * 65536 + (dragged ? 60000 : raise) } });
  w->placed = true;
  w->open_set = true;
  w->open = open;
  // Dragged: lifted (fainter, a little smaller), so the drop sites and what's under show.
  f32 lift = dragged && ek_ui_drag_moved(ui) ? 1.0f : 0.0f;
  w->lift_t += (lift - w->lift_t) * ui->rate_fast;
  if (ek_absf(lift - w->lift_t) < 0.01f) w->lift_t = lift;
  if (!w->sized) w->size = size;
  // A press anywhere on it brings it to the front.
  if (ui->in.mouse_pressed[0] && ek_ui_inside(w->rect, ui->in.mouse) && ui->hover_ui) {
    w->raise = ++ui->top_raise;
    w->desc.floating.z = EK_UI_WINDOW_Z + d.z * 65536 + w->raise;
  }
  if (!d.no_title) {
    ek_ui_box_t *bar = ek_ui_box_begin(ui, sp_str_lit("##title"), &(ek_ui_box_desc_t){
      .width = EK_UI_GROW(), .height = EK_UI_FIXED(ek_ui_row_h(ui) + 4), .padding = EK_UI_PAD_XY(8, 0), .gap = 6,
      .align_y = EK_UI_ALIGN_CENTER, .background = t->background_alt,
      .radii = { t->window_radius, t->window_radius, open ? 0.0f : t->window_radius, open ? 0.0f : t->window_radius },
      .flags = EK_UI_CLICKABLE, .kind = EK_UI_KIND_TITLE, .cursor = EK_CURSOR_RESIZE_ALL });
    ek_ui_signal_t s = ek_ui_signal(ui, bar);
    if (s.pressed && !ui->nav_activate) {
      ui->drag_window = key;
      ui->drag_grab = (ek_vec2_t){ ui->in.mouse.x - w->rect.x, ui->in.mouse.y - w->rect.y };
    }
    if (s.double_clicked) w->open = open = !open;
    // The collapse arrow (its own button, for keys and pads too).
    ek_ui_box_t *arrow = ek_ui_box_begin(ui, sp_str_lit("##collapse"), &(ek_ui_box_desc_t){
      .width = EK_UI_FIXED(16), .height = EK_UI_FIXED(16), .radius = 3, .icon = EK_UI_ICON_CHEVRON,
      .icon_t = ek_ui_animate(ui, bar, open ? 1.0f : 0.0f), .icon_color = t->text_weak,
      .flags = EK_UI_CLICKABLE | EK_UI_NAV | EK_UI_HOT_EFFECTS, .kind = EK_UI_KIND_BUTTON });
    if (ek_ui_signal(ui, arrow).clicked) w->open = open = !open;
    ek_ui_box_end(ui);
    if (d.icon != EK_UI_ICON_NONE) {
      ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
        .width = EK_UI_FIXED(14), .height = EK_UI_FIXED(14), .icon = d.icon, .icon_t = 1, .icon_color = t->accent, .kind = EK_UI_KIND_ICON });
      ek_ui_box_end(ui);
    }
    ek_ui_text_box(ui, (sp_str_t){0}, ek_ui_display(title), NULL, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
    ek_ui_spacer(ui);
    if (d.open && ek_ui_pill_button(ui, "##close", EK_UI_ICON_CLOSE, ek_ui_row_h(ui) + 4.0f, NULL)) *d.open = false;
    ek_ui_box_end(ui);
    // Keep the title bar on screen.
    f32 sw = ui->in.size.x * k, sh = ui->in.size.y * k;
    w->pos.x = EK_CLAMP(pos.x, 40.0f - w->rect.width * k, sw - 40.0f);
    w->pos.y = EK_CLAMP(pos.y, 0.0f, sh - 24.0f);
    w->desc.floating.offset = (ek_vec2_t){ w->pos.x * ui->in.scale, w->pos.y * ui->in.scale };
  } else {
    w->pos = pos;
  }
  if (!open) {
    wf->kind = 1;
    return false;
  }
  if (!d.no_title) {
    ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .height = EK_UI_FIXED(1), .background = t->border });
    ek_ui_box_end(ui);
  }
  // Resizing from the right edge, the bottom edge and the corner.
  if (d.resizable) {
    const struct { ek_ui_point_t at; f32 w, h; bool x, y; ek_cursor_t cursor; const char *key; } grips[3] = {
      { EK_UI_RIGHT_TOP, 6, 0, true, false, EK_CURSOR_RESIZE_EW, "##rx" },
      { EK_UI_LEFT_BOTTOM, 0, 6, false, true, EK_CURSOR_RESIZE_NS, "##ry" },
      { EK_UI_RIGHT_BOTTOM, 16, 16, true, true, EK_CURSOR_RESIZE_NWSE, "##rxy" },
    };
    for (u32 g = 0; g < 3; g++) {
      ek_ui_box_t *grip = ek_ui_box_begin(ui, sp_cstr_as_str(grips[g].key), &(ek_ui_box_desc_t){
        .width = grips[g].w > 0.0f ? EK_UI_FIXED(grips[g].w) : EK_UI_PERCENT(1),
        .height = grips[g].h > 0.0f ? EK_UI_FIXED(grips[g].h) : EK_UI_PERCENT(1),
        .icon = g == 2 ? EK_UI_ICON_GRIP : EK_UI_ICON_NONE, .icon_t = 1, .icon_color = t->text_weak,
        .flags = EK_UI_CLICKABLE, .kind = EK_UI_KIND_GRIP, .cursor = grips[g].cursor,
        .floating = { .kind = EK_UI_FLOAT_PARENT, .self = grips[g].at, .to = grips[g].at, .z = 2 } });
      ek_ui_signal_t s = ek_ui_signal(ui, grip);
      if (s.down) {
        if (!w->sized) w->size = (ek_vec2_t){ w->rect.width * k, w->rect.height * k };
        w->sized = true;
        if (grips[g].x) w->size.x = EK_MAX(w->size.x + s.drag.x * k, 140.0f);
        if (grips[g].y) w->size.y = EK_MAX(w->size.y + s.drag.y * k, 80.0f);
        w->desc.width = EK_UI_FIXED(w->size.x * ui->in.scale);
        w->desc.height = EK_UI_FIXED(w->size.y * ui->in.scale);
      }
      ek_ui_box_end(ui);
    }
  }
  // A window that fits its content scrolls too: it may be cut at the screen's edge.
  bool fixed_h = w->desc.height.kind == EK_UI_SIZE_FIXED;
  ek_ui_scroll_begin_key(ui, ek_ui_key_mix(key, "##content"), title, &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .height = fixed_h ? EK_UI_GROW() : EK_UI_FIT(), .direction = EK_UI_COLUMN,
    .padding = EK_UI_PAD(d.no_padding ? 0.0f : t->padding * 1.25f), .gap = d.no_padding ? 0.0f : t->gap,
    .scroll_y = !d.no_scroll, .clip = true });
  wf->kind = 0;
  return true;
}

void ek_ui_window_end(ek_ui_t *ui) {
  EK_ASSERT(ui->window_depth && "ek_ui_window_end without a begin");
  if (!ui->window_depth) return;
  ui->window_depth--;
  u8 kind = ui->windows[EK_MIN(ui->window_depth, EK_UI_WINDOWS - 1u)].kind;
  if (kind == 0) { // content, then the window
    ek_ui_scroll_end(ui);
    ek_ui_box_end(ui);
  } else if (kind == 1) {
    ek_ui_box_end(ui);
  } else if (kind == 2) { // docked: content, then the leaf (a parent push)
    ek_ui_scroll_end(ui);
    // A shade over a panel without the focus (drawn only: clicks go through).
    s32 leaf = ui->windows[EK_MIN(ui->window_depth, EK_UI_WINDOWS - 1u)].leaf;
    if (leaf >= 0 && !ek_ui_dock_focused(ui, &ui->dock[leaf])) {
      ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
        .width = EK_UI_PERCENT(1), .height = EK_UI_PERCENT(1), .background = ek_ui_theme(ui)->inactive_panel, .flags = EK_UI_NO_HIT,
        .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_LEFT_TOP, .to = EK_UI_LEFT_TOP } });
      ek_ui_box_end(ui);
    }
    ek_ui_parent_pop(ui);
  }
}

// ---------------------------------------------------------------------------
// Tab bars

void ek_ui_tab_bar_begin(ek_ui_t *ui, sp_str_t key) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  EK_ASSERT(ui->tab_bar_depth < EK_UI_TAB_BARS && "ui tab bars nested too deep");
  ek_ui_tab_bar_t *tb = &ui->tab_bars[EK_MIN(ui->tab_bar_depth, EK_UI_TAB_BARS - 1u)];
  ui->tab_bar_depth++;
  ek_ui_box_t *c = ek_ui_box_begin(ui, key, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .direction = EK_UI_COLUMN });
  ek_ui_box_desc_t bar_desc = ek_ui_tab_bar_desc(ui);
  ek_ui_box_t *bar = ek_ui_box_begin(ui, sp_str_lit("##bar"), &bar_desc);
  ek_ui_box_end(ui);
  ek_ui_box_t *content = ek_ui_box_begin(ui, sp_str_lit("##content"), &(ek_ui_box_desc_t){
    .width = EK_UI_GROW(), .direction = EK_UI_COLUMN, .padding = EK_UI_PAD(t->padding), .gap = t->gap,
    .border = t->border, .border_width = 1, .clip = true });
  ek_ui_box_end(ui);
  *tb = (ek_ui_tab_bar_t){ .container = (u32)(c - ui->boxes), .bar = (u32)(bar - ui->boxes), .content = (u32)(content - ui->boxes),
                           .shown = c->value };
}

bool ek_ui_tab(ek_ui_t *ui, sp_str_t label, const ek_ui_tab_t *opts) {
  EK_ASSERT(ui->tab_bar_depth && "ek_ui_tab outside a tab bar");
  if (!ui->tab_bar_depth) return false;
  ek_ui_tab_t o = opts ? *opts : (ek_ui_tab_t){0};
  ek_ui_tab_bar_t *tb = &ui->tab_bars[ui->tab_bar_depth - 1u];
  ek_ui_box_t *c = ek_ui_at(ui, tb->container);
  if (o.open && !*o.open) return false;
  ek_ui_parent_push(ui, ek_ui_at(ui, tb->bar));
  ek_ui_key_t key = ek_ui_key(ui, label);
  if (!tb->first) tb->first = key.v;
  tb->tab_count++;
  if (!tb->shown) tb->shown = c->value = key.v; // nothing selected yet: the first
  // The shown tab is fixed for the frame: a tab pressed after it in build
  // order would otherwise build its content too, the panel jumping for a frame.
  bool active = tb->shown == key.v;
  ek_ui_tab_out_t to;
  ek_ui_tab_build(ui, key, ek_ui_display(label), (ek_ui_tab_look_t){ .active = active, .closable = o.open != NULL, .icon = o.icon, .image = o.image }, &to);
  ek_ui_signal_t s = to.sig;
  if (to.closed) *o.open = false;
  if (s.pressed && !active) c->value = key.v; // shown from the next frame
  ek_ui_box_end(ui);
  ek_ui_parent_pop(ui);
  if (!active) return false;
  tb->seen_selected = true;
  ek_ui_parent_push(ui, ek_ui_at(ui, tb->content));
  return true;
}

// The shoulders (or Ctrl+Tab) switch the tabs of the bar nearest the nav
// focus: walking up from the focused box, the first bar that holds it, or else
// the first that sits beside one of its ancestors (a settings panel's tabs from
// its Back button). Not while a popup is open: it has the focus.
static void ek_ui_tabs_frame_end(ek_ui_t *ui) {
  if (!(ui->in.nav & (EK_UI_NAV_TAB_NEXT | EK_UI_NAV_TAB_PREV)) || !ui->tab_ended_count || ui->popup_count) return;
  u32 f = ek_ui_find(ui, ui->nav);
  if (!f || ek_ui_at(ui, f)->last_frame != ui->frame_index) return;
  u32 pick = 0;
  for (u32 a = f; a && !pick; a = ek_ui_at(ui, a)->parent) {
    for (u32 i = 0; i < ui->tab_ended_count && !pick; i++) {
      if (ui->tab_ended[i] == a) pick = a;
    }
    for (u32 i = 0; i < ui->tab_ended_count && !pick; i++) {
      if (ek_ui_at(ui, ui->tab_ended[i])->parent == a) pick = ui->tab_ended[i];
    }
  }
  if (!pick) return;
  ek_ui_box_t *c = ek_ui_at(ui, pick);
  ek_ui_box_t *bar = ek_ui_at(ui, c->first); // "##bar", the container's first child
  u32 n = 0, cur = 0;
  u64 keys[64];
  for (u32 i = bar->first; i && n < 64u; i = ek_ui_at(ui, i)->next) {
    if (ek_ui_at(ui, i)->desc.kind != EK_UI_KIND_TAB) continue;
    if (ek_ui_at(ui, i)->key.v == c->value) cur = n;
    keys[n++] = ek_ui_at(ui, i)->key.v;
  }
  if (!n) return;
  cur = (ui->in.nav & EK_UI_NAV_TAB_NEXT) ? (cur + 1u) % n : (cur + n - 1u) % n;
  c->value = keys[cur];
  ek_ui_nav_set(ui, (ek_ui_key_t){ keys[cur] });
}

void ek_ui_tab_end(ek_ui_t *ui) {
  ek_ui_parent_pop(ui);
}

void ek_ui_tab_bar_end(ek_ui_t *ui) {
  EK_ASSERT(ui->tab_bar_depth && "ek_ui_tab_bar_end without a begin");
  if (!ui->tab_bar_depth) return;
  ek_ui_tab_bar_t *tb = &ui->tab_bars[--ui->tab_bar_depth];
  ek_ui_box_t *c = ek_ui_at(ui, tb->container);
  if (!tb->seen_selected && tb->first) c->value = tb->first; // the selected one went: the first, next frame
  if (tb->tab_count > 1 && ui->tab_ended_count < EK_UI_TAB_ENDED) ui->tab_ended[ui->tab_ended_count++] = tb->container;
  ek_ui_box_end(ui);
}
