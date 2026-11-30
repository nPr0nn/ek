// The UI core (ek_ui.h): keys and the box cache, the frame's tree, scopes,
// layout, signals, animation, navigation, popups' state, the draw list and the
// hit list. Pure: no ek_t, text is measured through the host. Unity fragment.
//
// Boxes live in one fixed pool, linked by index (0 is a sink for overflow:
// built into, never laid out). Keyed boxes are found again through a hash of
// their key; a box not built in a frame is freed when the next one begins
// (its draw items stay valid until then). Interaction runs one frame behind
// layout, as in every immediate UI: hovering and navigation use the last
// layout's lists (boxes in draw order with their visible rects), so floating
// boxes and clipping decide what the mouse is over.

#define EK_UI_HASH_SLOTS 16384u    // key slots (a power of two)
#define EK_UI_STACK 128u           // nesting depth
#define EK_UI_MEASURE_SLOTS 32768u // text measurements kept (a power of two): a few per text box
#define EK_UI_FRAME_BYTES EK_MB(64)
#define EK_UI_THEMES 16u           // theme scopes deep
#define EK_UI_THEME_SLOTS 256u     // theme scopes a frame
#define EK_UI_POPUPS 16u           // open popups (nested)
#define EK_UI_TAB_BARS 8u   // nested at once
#define EK_UI_TAB_ENDED 64u // in a frame
#define EK_UI_WINDOWS 32u
#define EK_UI_FORMS 8u        // nested at once
#define EK_UI_TABLES 4u       // nested at once
#define EK_UI_TABLE_COLUMNS 32u
#define EK_UI_SAME_GROUPS 64u // same_width groups a frame
#define EK_UI_TREE_DEPTH 32u
#define EK_UI_CARDS 16u       // nested at once
#define EK_UI_TOASTS 8u       // on screen at once (a new one pushes the oldest out)
#define EK_UI_WINDOW_Z (1 << 20)   // floating windows above what floats inside panels (knobs, scrollbars, shades)
#define EK_UI_POPUP_Z (1 << 24)    // popups above windows (whose z is EK_UI_WINDOW_Z + z * 65536 + raises)
#define EK_UI_TIP_Z (1 << 26)

// Flags only the core uses.
#define EK_UI_MULTILINE (1u << 25)   // a text area: Tab indents in it instead of moving on
#define EK_UI_NO_HIT (1u << 26)      // drawn only: never under the mouse (a shade over an inactive panel)
#define EK_UI_KEEPS_FOCUS (1u << 27) // pressing it leaves the text field its keyboard (the on-screen keyboard's keys)
#define EK_UI_NAV_KEEPS_X (1u << 28) // left and right adjust it (sliders): navigation doesn't leave sideways
#define EK_UI_HIT_SCROLL_X (1u << 30)
#define EK_UI_HIT_SCROLL_Y (1u << 31)

struct ek_ui_box {
  // This frame's tree and layout first: the layout passes walk every box and
  // read only these and the description's layout half (a box is ~460 bytes).
  u32 parent, first, last, next;
  u32 order;
  s32 z;           // floating: its z plus its floating ancestors'
  f32 pref[2], min[2], size_px[2], at[2];
  f32 text_h;      // wrapped text height at the final width
  f32 wrap;        // the width it wrapped at; 0: one line
  bool is_text;
  bool text_breaks; // has a space to wrap at
  u64 text_hash;   // its text's, for the measure cache (hashed once, at build)
  ek_vec2_t text_line; // its size on one line
  ek_vec2_t scroll; // kept: its children's offset (scrolling boxes)
  ek_ui_box_desc_t desc; // lengths in pixels
  sp_str_t text;
  ek_ui_text_style_t text_style; // resolved at begin (pixels)
  u32 theme;       // the theme scope it was built under
  // Kept across frames (keyed boxes).
  ek_ui_key_t key;
  u32 hash_next;
  bool used;
  u64 last_frame;  // the frame it was last built in
  u64 frames;      // consecutive frames built
  ek_rect_t rect;  // the last layout, pixels
  f32 hot, active, focus, anim;
  f32 open_t;      // EK_UI_POP_IN: 0..1 since it appeared
  f32 lift_t;      // a window being dragged: lifted (fainter, a little smaller)
  f32 bar_t, bar_idle; // scrolling boxes: the scrollbar's visibility, seconds without activity
  f32 fade_t[2];   // scrolling boxes: the shade at the start and end edges (more content that way)
  f32 anim_at[2];  // EK_UI_ANIMATE_X/Y: where it is drawn on the way to at
  ek_vec2_t scroll_target, content;
  ek_vec2_t pos, size; // windows: where the user put them and how big (logical pixels)
  bool placed, sized, open, open_set;
  s32 raise;       // windows: brought to the front
  u64 value;       // widgets' own (a tab bar's selected tab)
  f32 fvalue;      // (a colour picker's hue, a drag's remainder)
  bool warned;     // a duplicate key was reported
};

typedef struct {
  ek_ui_key_t key;
  ek_rect_t rect;  // visible part
  u32 flags;       // the box's, | scroll bits
  ek_cursor_t cursor;
} ek_ui_hit_t;

typedef struct {
  ek_ui_key_t key;
  ek_rect_t rect;
  ek_ui_key_t group; // the nearest NAV_GROUP ancestor's key (popups, modals); 0: none
  u32 flags;
} ek_ui_nav_t;

typedef struct {
  u64 hash;
  u32 font;
  f32 size, wrap;
  ek_vec2_t result;
  u64 frame;
} ek_ui_measure_entry_t;

typedef struct {
  ek_ui_key_t key;
  ek_ui_popup_t at;
  ek_ui_key_t opener;   // the box that opened it (its clicks toggle, not close)
  ek_ui_key_t nav_back; // where navigation returns when it closes
  u64 opened, built;    // frames
  ek_rect_t rect;       // its box last frame
} ek_ui_popup_state_t;

typedef struct {
  u32 box, body;               // box indices
  u32 count;                   // columns
  f32 width[EK_UI_TABLE_COLUMNS]; // this frame's (logical pixels; 0: grows)
  u32 cell, rows;              // cells begun in the open row; rows built
  bool row_open, cell_open, scrolls, stripes;
  u32 tail;                    // rows after the ones in view (space at the end)
  f32 row_h;                   // logical pixels
  ek_ui_sort_t sort;
} ek_ui_table_frame_t;

typedef struct {
  u32 container, bar, content; // box indices
  bool seen_selected;
  u64 first;                   // the first tab built
  u64 shown;                   // the tab whose content this frame builds (a press shows the next frame)
  u32 tab_count;
} ek_ui_tab_bar_t;

typedef struct {
  u8 kind;   // 0 floating open, 1 nothing to end but the window, 2 docked open, 3 nothing at all
  s32 leaf;  // docked: its leaf
} ek_ui_window_frame_t;

// Docking (ek_ui_dock.c): trees of splits per dockspace, leaves of tabs.
#define EK_UI_DOCK_NODES 128u
#define EK_UI_DOCK_TABS 16u
#define EK_UI_DOCK_WINDOWS 128u

typedef struct {
  u64 space;     // its dockspace's key; 0: a free node
  u16 parent;    // index + 1; 0: the root
  u16 child[2];  // index + 1
  u8 split;      // 0 a leaf, 1 side by side, 2 stacked
  f32 ratio;     // the first child's share
  u64 tabs[EK_UI_DOCK_TABS];
  u32 tab_count;
  u64 active;
  u32 content;   // this frame's content box (index), when content_frame is the frame
  u64 content_frame;
  ek_rect_t rect;       // last frame's, pixels: the node (a leaf: tabs and panel)
  ek_rect_t panel_rect; // a leaf's panel under its tabs
  ek_rect_t bar_rect;   // a leaf's tab bar
  u64 last_active;      // the active tab last frame (a change scrolls it into view)
  bool fresh;           // ek_ui_dock_place's mark on the new place
  f32 shown;            // the ratio drawn, easing to ratio (a new panel opens from nothing)
  bool shown_set;
} ek_ui_dock_node_t;

typedef struct {
  u64 key;
  c8 title[64];
  u32 title_len;
  ek_ui_icon_t icon;
  bool closable;
  bool close;    // its tab's close button was clicked
  u64 frame;     // last built
} ek_ui_dock_window_t;

typedef struct {
  u64 key;
  ek_vec2_t pos, size; // logical pixels
  bool placed, sized, open;
} ek_ui_window_restore_t;

typedef struct {
  c8 text[160];
  u32 len;
  ek_ui_tone_t tone;
  f32 age;    // seconds of game time shown
  u64 id;
} ek_ui_toast_t;

struct ek_ui {
  ek_arena_t *arena;
  ek_arena_t *frame;
  ek_ui_host_t host;
  ek_ui_box_t *boxes; // EK_UI_MAX_BOXES + 1; [0] is the sink
  u32 free_head;
  u32 *hash;
  u64 frame_index;
  ek_ui_input_t in;
  ek_vec2_t prev_mouse;
  f64 time;
  f32 rate;      // this frame's animation step toward targets (hover, release)
  f32 rate_fast; // menus opening, tabs growing, the dock preview (raddebugger's 70 to the hover's 60)
  f32 fx_alpha, fx_scale; // while emitting: the enclosing pop-in's opacity and scale about fx_pivot
  ek_vec2_t fx_pivot;
  f32 ease; // and scrolling's
  f32 user_scale;
  // Themes: [0] is the base; boxes keep the index of the one they were built under.
  ek_ui_theme_t base;
  ek_ui_theme_t *themes; // this frame's scopes, kept until the next begin (draw items point at them)
  u32 theme_count, theme_top;
  u32 theme_stack[EK_UI_THEMES];
  u32 theme_depth;
  u32 disabled_depth;
  bool disabled_stack[EK_UI_STACK];
  // Building.
  u32 root;
  u32 stack[EK_UI_STACK];
  ek_ui_key_t seeds[EK_UI_STACK];
  u32 depth;
  u32 order;
  u32 *built;  // this frame's boxes, in build order
  u32 built_count;
  u32 last_box;
  // Interaction.
  ek_ui_key_t hot, active, focus; // focus: the text field being edited
  ek_cursor_t hot_cursor;
  ek_ui_key_t last_click;
  f64 last_click_time;
  ek_vec2_t press_pos;
  bool hover_ui;
  ek_ui_hit_t *hits[2];
  u32 hit_count[2];
  u32 hit_cur;
  s32 top_raise;
  // Navigation.
  ek_ui_key_t nav;          // the navigation focus
  bool nav_visible;         // its ring shows (keys or a pad were used since the mouse)
  bool nav_activate;        // pressed from the keyboard or a pad this frame
  bool nav_moved;           // it moved this frame: scroll it into view
  bool nav_gamepad_on;
  // The on-screen keyboard (ek_ui_keyboard.c).
  ek_ui_keyboard_mode_t osk_mode;
  bool osk_open, osk_shift, osk_symbols, osk_fresh;
  bool cancel_used;         // this frame's Escape / east closed something of the UI's
  ek_ui_key_t osk_field;    // the field it types into
  c8 osk_text[64];          // typed on it, for the next frame's input
  u32 osk_len, osk_keys;
  u32 nav_built;            // the order + 1 of the box with the nav key this frame (0: not built)
  ek_ui_nav_t *navs[2];
  u32 nav_count[2];
  // Popups.
  ek_ui_popup_state_t popups[EK_UI_POPUPS];
  u32 popup_count;
  u32 popup_building;       // depth + 1 of the popup being built; 0: none
  u32 popup_stack[EK_UI_POPUPS];
  u32 popup_stack_depth;
  ek_ui_key_t popup_opener; // the last signal's box: what a popup opened now belongs to
  ek_ui_key_t popup_nav_first[EK_UI_POPUPS]; // the first navigation stop built in each popup this frame
  bool popup_nav_enter[EK_UI_POPUPS];        // the focus goes into it at its end (opened from the keyboard)
  c8 color_hex[16];                          // the open colour picker's hex field
  f64 undo_time;                             // the last edit (typing in a run is one undo step)
  // Widgets' state.
  ek_ui_tab_bar_t tab_bars[EK_UI_TAB_BARS];
  u32 tab_bar_depth;
  u32 tab_ended[EK_UI_TAB_ENDED]; // this frame's tab bars (container boxes), inner ones first
  u32 tab_ended_count;
  ek_ui_table_frame_t tables[EK_UI_TABLES];
  u32 table_depth;
  u32 forms[EK_UI_FORMS];    // the open forms' label groups
  u32 form_depth;
  bool edit_no_placeholder; // a text field in a form: its label is beside it
  u32 same_id[EK_UI_SAME_GROUPS]; // this layout's same_width groups and their widths
  f32 same_w[EK_UI_SAME_GROUPS];
  u32 same_count;
  ek_ui_window_frame_t windows[EK_UI_WINDOWS];
  u32 window_depth;
  u32 menu_bar;             // the menu bar being built (box index); 0: none
  u32 tree_depth;
  ek_ui_key_t tree_keys[EK_UI_TREE_DEPTH]; // open nodes' keys: their children's seeds
  ek_ui_box_t *tree_last;
  // Window dragging (by title or by a tab out of a dock) and docking.
  ek_ui_key_t drag_window;
  ek_vec2_t drag_grab;      // the mouse from the window's corner, pixels
  s32 drop_node;            // -1: none
  s32 drop_index;           // a tab bar's slot (-1: the end; centre drops)
  f32 drop_ratio;           // a split's share for the new panel
  bool drop_cancel;         // over the dragged tab's own place: a release does nothing
  bool drag_docked;         // dragging a docked tab: it stays until the drop (raddebugger's)
  u64 dock_focus;           // a window in the focused panel (its tab or a press inside it)
  u64 ghost_frame;          // the dragged tab's tag is built once a frame
  u64 preview_window;       // the dragged tab's window, shown live in its tag (this frame; 0: none)
  u32 preview_box;          // the tag's box it is drawn into
  s32 drop_tab_leaf;        // the leaf whose bar shows the placeholder (-1: none)
  u64 tab_menu_window;      // the window whose tab menu is open
  ek_ui_key_t press_box;    // the topmost box under this frame's press (clickable or not)
  ek_ui_dock_side_t drop_side;
  ek_rect_t drop_rect;
  f32 drop_preview[4];      // the preview's animated edges (x0 y0 x1 y1, pixels)
  u64 drop_preview_frame;   // when last shown: after a pause it grows from its centre again
  ek_ui_dock_node_t dock[EK_UI_DOCK_NODES];
  ek_ui_dock_window_t dock_windows[EK_UI_DOCK_WINDOWS];
  ek_ui_window_restore_t restore[EK_UI_DOCK_WINDOWS]; // loaded floating places, taken by the windows' first build
  u32 restore_count;
  u8 restore_open;          // the restore just taken: 1 open, 2 collapsed
  // Layout output.
  ek_ui_draw_item_t *items;
  u32 item_count;
  // Text editing (one field has the keyboard at a time).
  u32 caret, anchor;
  bool caret_reset;
  f32 blink;
  ek_vec2_t caret_anim;     // where the caret's trail starts (text pixels), easing to the caret
  u64 caret_anim_key;       // the field it belongs to
  f32 caret_x_goal;          // up and down keep the column; < 0: take it from the caret
  bool ime_valid;
  ek_rect_t ime_rect;
  c8 *undo;                  // states of the edited text, back to back
  u32 undo_offsets[64];      // each state's start
  u32 undo_carets[64];
  u32 undo_count, undo_pos;  // states kept; the one shown
  ek_ui_key_t undo_key;      // the field they belong to
  ek_ui_key_t tip_key;
  f32 tip_time;
  sp_str_t clip_in, clip_out;
  ek_ui_measure_entry_t *measures;
  // Controls for apps (ek_ui_controls.c).
  bool card_rows[EK_UI_CARDS]; // open cards: true when their children are in a row box
  u32 card_depth;
  ek_ui_toast_t toasts[EK_UI_TOASTS];
  u32 toast_count;
  u64 toast_next;
  c8 palette_query[128];       // the command palette's (one is open at a time)
  u32 palette_sel;
  bool palette_fresh;          // opened: its field takes the keyboard when built
};

#define EK_UI_UNDO_BYTES (256u * 1024u)

static ek_ui_box_t *ek_ui_at(ek_ui_t *ui, u32 i) {
  return &ui->boxes[i];
}

static ek_ui_theme_t ek_ui_theme_defaults(ek_ui_theme_t t);
static void ek_ui_keyboard_start(ek_ui_t *ui, ek_ui_key_t field, bool by_gamepad); // ek_ui_keyboard.c
static void ek_ui_toasts_build(ek_ui_t *ui);                                         // ek_ui_controls.c

ek_ui_t *ek_ui_create(ek_arena_t *arena, const ek_ui_host_t *host) {
  ek_ui_t *ui = EK_PUSH(arena, ek_ui_t);
  ui->arena = arena;
  ui->frame = ek_arena_create(EK_UI_FRAME_BYTES);
  if (host) ui->host = *host;
  ui->boxes = EK_PUSH_ARRAY(arena, ek_ui_box_t, EK_UI_MAX_BOXES + 1u);
  ui->hash = EK_PUSH_ARRAY(arena, u32, EK_UI_HASH_SLOTS);
  for (u32 i = EK_UI_MAX_BOXES; i >= 1; i--) {
    ui->boxes[i].hash_next = ui->free_head;
    ui->free_head = i;
  }
  ui->built = EK_PUSH_ARRAY(arena, u32, EK_UI_MAX_BOXES);
  ui->hits[0] = EK_PUSH_ARRAY(arena, ek_ui_hit_t, EK_UI_MAX_BOXES);
  ui->hits[1] = EK_PUSH_ARRAY(arena, ek_ui_hit_t, EK_UI_MAX_BOXES);
  ui->navs[0] = EK_PUSH_ARRAY(arena, ek_ui_nav_t, EK_UI_MAX_BOXES);
  ui->navs[1] = EK_PUSH_ARRAY(arena, ek_ui_nav_t, EK_UI_MAX_BOXES);
  ui->items = EK_PUSH_ARRAY(arena, ek_ui_draw_item_t, EK_UI_MAX_BOXES);
  ui->measures = EK_PUSH_ARRAY(arena, ek_ui_measure_entry_t, EK_UI_MEASURE_SLOTS);
  ui->undo = EK_PUSH_ARRAY(arena, c8, EK_UI_UNDO_BYTES);
  ui->base = ek_ui_theme_defaults(ek_ui_theme_dark());
  ui->nav_gamepad_on = true;
  ui->drop_node = -1;
  ui->caret_x_goal = -1.0f;
  return ui;
}

void ek_ui_set_scale(ek_ui_t *ui, f32 scale) {
  ui->user_scale = EK_MAX(scale, 0.0f);
}

f32 ek_ui_scale(ek_ui_t *ui) {
  return ui->in.scale > 0.0f ? ui->in.scale : 1.0f;
}

bool ek_ui_cancel_used(ek_ui_t *ui) {
  return ui->cancel_used;
}

void ek_ui_set_gamepad_nav(ek_ui_t *ui, bool on) {
  ui->nav_gamepad_on = on;
}

// Zero lengths take the defaults, so a theme made field by field works.
static ek_ui_theme_t ek_ui_theme_defaults(ek_ui_theme_t t) {
  if (t.font_size <= 0.0f) t.font_size = 14.0f;
  if (t.scrollbar_width <= 0.0f) t.scrollbar_width = 10.0f;
  return t;
}

void ek_ui_set_theme(ek_ui_t *ui, const ek_ui_theme_t *theme) {
  ui->base = ek_ui_theme_defaults(*theme);
  if (ui->themes) ui->themes[0] = ui->base;
}

const ek_ui_theme_t *ek_ui_theme(ek_ui_t *ui) {
  return ui->themes ? &ui->themes[ui->theme_top] : &ui->base;
}

void ek_ui_theme_push(ek_ui_t *ui, const ek_ui_theme_t *theme) {
  EK_ASSERT(ui->theme_depth < EK_UI_THEMES && ui->themes && "ek_ui_theme_push: too deep, or outside a frame");
  if (ui->theme_depth >= EK_UI_THEMES || !ui->themes) return;
  u32 i = ui->theme_count < EK_UI_THEME_SLOTS ? ui->theme_count++ : EK_UI_THEME_SLOTS - 1u;
  ui->themes[i] = ek_ui_theme_defaults(*theme);
  ui->theme_stack[ui->theme_depth++] = ui->theme_top;
  ui->theme_top = i;
}

void ek_ui_theme_pop(ek_ui_t *ui) {
  EK_ASSERT(ui->theme_depth && "ek_ui_theme_pop without a push");
  if (ui->theme_depth) ui->theme_top = ui->theme_stack[--ui->theme_depth];
}

void ek_ui_disabled_push(ek_ui_t *ui, bool disabled) {
  if (ui->disabled_depth < EK_UI_STACK) ui->disabled_stack[ui->disabled_depth++] = disabled;
}

void ek_ui_disabled_pop(ek_ui_t *ui) {
  if (ui->disabled_depth) ui->disabled_depth--;
}

static bool ek_ui_is_disabled(ek_ui_t *ui) {
  for (u32 i = 0; i < ui->disabled_depth; i++) {
    if (ui->disabled_stack[i]) return true;
  }
  return false;
}

// ---------------------------------------------------------------------------
// Keys: FNV-1a over the string, seeded by the nearest keyed ancestor's.

static u64 ek_ui_hash(u64 seed, sp_str_t s) {
  u64 h = seed ? seed : 14695981039346656037ull;
  for (u32 i = 0; i < s.len; i++) {
    h ^= (u8)s.data[i];
    h *= 1099511628211ull;
  }
  return h ? h : 1u;
}

// What a key string shows: the part before "##".
static sp_str_t ek_ui_display(sp_str_t s) {
  for (u32 i = 0; i + 1u < s.len; i++) {
    if (s.data[i] == '#' && s.data[i + 1u] == '#') return (sp_str_t){ s.data, i };
  }
  return s;
}

ek_ui_key_t ek_ui_key(ek_ui_t *ui, sp_str_t key) {
  if (!key.len) return (ek_ui_key_t){0};
  ek_ui_key_t seed = ui->depth ? ui->seeds[ui->depth - 1u] : (ek_ui_key_t){0};
  return (ek_ui_key_t){ ek_ui_hash(seed.v, key) };
}

// Keys that don't depend on where they are built (popups, windows).
static ek_ui_key_t ek_ui_key_global(sp_str_t key) {
  return key.len ? (ek_ui_key_t){ ek_ui_hash(0, key) } : (ek_ui_key_t){0};
}

static ek_ui_key_t ek_ui_key_mix(ek_ui_key_t base, const char *salt) {
  return (ek_ui_key_t){ ek_ui_hash(base.v ? base.v : 1u, sp_cstr_as_str(salt)) };
}

static u32 ek_ui_find(ek_ui_t *ui, ek_ui_key_t key) {
  if (!key.v) return 0;
  for (u32 i = ui->hash[key.v & (EK_UI_HASH_SLOTS - 1u)]; i; i = ui->boxes[i].hash_next) {
    if (ui->boxes[i].key.v == key.v) return i;
  }
  return 0;
}

static void ek_ui_free(ek_ui_t *ui, u32 i) {
  ek_ui_box_t *b = &ui->boxes[i];
  if (b->key.v) { // out of its hash chain
    u32 *link = &ui->hash[b->key.v & (EK_UI_HASH_SLOTS - 1u)];
    while (*link && *link != i) link = &ui->boxes[*link].hash_next;
    if (*link) *link = b->hash_next;
  }
  *b = (ek_ui_box_t){ .hash_next = ui->free_head };
  ui->free_head = i;
}

static u32 ek_ui_alloc(ek_ui_t *ui, ek_ui_key_t key) {
  u32 i = ui->free_head;
  if (!i) return 0; // full: the sink
  ui->free_head = ui->boxes[i].hash_next;
  ui->boxes[i] = (ek_ui_box_t){ .key = key, .used = true };
  if (key.v) {
    u32 *head = &ui->hash[key.v & (EK_UI_HASH_SLOTS - 1u)];
    ui->boxes[i].hash_next = *head;
    *head = i;
  }
  return i;
}

// ---------------------------------------------------------------------------
// Frames

ek_color_t ek_ui_mix(ek_color_t a, ek_color_t b, f32 t) {
  t = EK_CLAMP(t, 0.0f, 1.0f);
  return (ek_color_t){ (u8)((f32)a.r + ((f32)b.r - (f32)a.r) * t + 0.5f), (u8)((f32)a.g + ((f32)b.g - (f32)a.g) * t + 0.5f),
                       (u8)((f32)a.b + ((f32)b.b - (f32)a.b) * t + 0.5f), (u8)((f32)a.a + ((f32)b.a - (f32)a.a) * t + 0.5f) };
}

static ek_color_t ek_ui_alpha(ek_color_t c, f32 a) {
  c.a = (u8)EK_CLAMP((f32)c.a * a + 0.5f, 0.0f, 255.0f);
  return c;
}

static bool ek_ui_inside(ek_rect_t r, ek_vec2_t p) {
  return p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height;
}

static void ek_ui_popups_press(ek_ui_t *ui, ek_ui_key_t pressed_on);
static void ek_ui_nav_begin(ek_ui_t *ui);
static void ek_ui_popup_close_from(ek_ui_t *ui, u32 index);

void ek_ui_frame_begin(ek_ui_t *ui, const ek_ui_input_t *input) {
  // Last frame's boxes: unkeyed ones and keyed ones not built go.
  for (u32 i = 1; i <= EK_UI_MAX_BOXES; i++) {
    ek_ui_box_t *b = &ui->boxes[i];
    if (b->used && (!b->key.v || b->last_frame != ui->frame_index)) ek_ui_free(ui, i);
  }
  ui->frame_index++;
  ek_arena_clear(ui->frame);
  ui->prev_mouse = ui->in.mouse;
  ui->in = *input;
  if (ui->user_scale > 0.0f) ui->in.scale = ui->user_scale;
  if (ui->in.scale <= 0.0f) ui->in.scale = 1.0f;
  ui->in.text = (sp_str_t){ ek_arena_cstr(ui->frame, input->text), input->text.len };
  if (ui->osk_len || ui->osk_keys) { // the on-screen keyboard's last frame, as if typed
    c8 *joined = ek_arena_push(ui->frame, (u64)ui->in.text.len + ui->osk_len + 1u, 1);
    EK_MEM_COPY(joined, ui->in.text.data, ui->in.text.len);
    EK_MEM_COPY(joined + ui->in.text.len, ui->osk_text, ui->osk_len);
    ui->in.text = (sp_str_t){ joined, ui->in.text.len + ui->osk_len };
    ui->in.keys |= ui->osk_keys;
    ui->osk_len = ui->osk_keys = 0;
  }
  ui->time += (f64)input->dt;
  if (ui->frame_index == 1) ui->prev_mouse = ui->in.mouse;
  ui->clip_out = ui->clip_in = (sp_str_t){0}; // last frame's paste lived in the frame arena, cleared above
  ui->ime_valid = false;
  // Theme scopes: [0] is the base.
  ui->themes = EK_PUSH_ARRAY(ui->frame, ek_ui_theme_t, EK_UI_THEME_SLOTS);
  ui->themes[0] = ui->base;
  ui->theme_count = 1;
  ui->theme_top = 0;
  ui->theme_depth = 0;
  ui->disabled_depth = 0;
  // raddebugger's model: value += (target - value) * (1 - 2^(-k dt)); k = 60
  // settles hover in ~110 ms, menus open at 70.
  f32 speed = EK_MAX(ui->base.animation, 0.0f);
  ui->rate = speed > 0.0f ? 1.0f - ek_exp2f(-input->dt * speed) : 1.0f;
  ui->rate_fast = speed > 0.0f ? 1.0f - ek_exp2f(-input->dt * speed * (70.0f / 60.0f)) : 1.0f;
  ui->ease = 1.0f - ek_exp2f(-input->dt * 30.0f);

  // What the mouse is over, from the last layout: the topmost box under it.
  const ek_ui_hit_t *hits = ui->hits[ui->hit_cur];
  ek_ui_key_t over = {0}, scroll_x = {0}, scroll_y = {0};
  u32 over_flags = 0;
  ui->hover_ui = false;
  ui->hot_cursor = EK_CURSOR_ARROW;
  bool found = false;
  if (ui->in.mouse_pressed[0]) ui->press_box = (ek_ui_key_t){0};
  for (u32 i = ui->hit_count[ui->hit_cur]; i-- > 0;) {
    if (!ek_ui_inside(hits[i].rect, ui->in.mouse)) continue;
    if (!found && (hits[i].flags & (EK_UI_CLICKABLE | EK_UI_OPAQUE))) {
      found = true;
      if (ui->in.mouse_pressed[0]) ui->press_box = hits[i].key;
      ui->hover_ui = true;
      if (hits[i].flags & EK_UI_CLICKABLE) {
        over = hits[i].key;
        over_flags = hits[i].flags;
        ui->hot_cursor = hits[i].cursor;
      }
    }
    if (!scroll_x.v && (hits[i].flags & EK_UI_HIT_SCROLL_X)) scroll_x = hits[i].key;
    if (!scroll_y.v && (hits[i].flags & EK_UI_HIT_SCROLL_Y)) scroll_y = hits[i].key;
  }
  // While a box is held nothing else is hot.
  ui->hot = ui->active.v && ui->active.v != over.v ? (ek_ui_key_t){0} : over;
  if (ui->active.v) {
    u32 a = ek_ui_find(ui, ui->active);
    if (a) ui->hot_cursor = ui->boxes[a].desc.cursor;
  }
  if (ui->in.mouse_pressed[0] || ui->in.mouse_pressed[1]) {
    if (ui->in.mouse_pressed[0]) {
      ui->active = over;
      ui->press_pos = ui->in.mouse;
    }
    // A click elsewhere takes the keyboard away; on a text field, gives it.
    ek_ui_key_t focus = (over_flags & EK_UI_TEXT_INPUT) && ui->in.mouse_pressed[0] ? over : (ek_ui_key_t){0};
    if (over_flags & EK_UI_KEEPS_FOCUS) focus = ui->focus;
    if (focus.v != ui->focus.v) ui->caret_reset = true;
    ui->focus = focus;
    if (over.v && (over_flags & EK_UI_NAV)) ui->nav = over; // keys go on from where the mouse was
    ui->nav_visible = false;
    ek_ui_popups_press(ui, over);
  }
  if (ui->in.mouse_moved && !ui->in.nav) ui->nav_visible = false;
  // The wheel scrolls the innermost scrolling box under the mouse (shift: sideways).
  ek_vec2_t wheel = ui->in.wheel;
  if (ui->in.mods & EK_MOD_SHIFT) wheel = (ek_vec2_t){ wheel.y, wheel.x };
  f32 step = 48.0f * ui->in.scale;
  if (wheel.y != 0.0f && !scroll_y.v && scroll_x.v) wheel = (ek_vec2_t){ wheel.y, 0.0f }; // only sideways (a tab bar)
  if (wheel.y != 0.0f && scroll_y.v) {
    u32 i = ek_ui_find(ui, scroll_y);
    if (i) ui->boxes[i].scroll_target.y -= wheel.y * step;
  }
  if (wheel.x != 0.0f && scroll_x.v) {
    u32 i = ek_ui_find(ui, scroll_x);
    if (i) ui->boxes[i].scroll_target.x -= wheel.x * step;
  }
  if (scroll_x.v || scroll_y.v) ui->hover_ui = true;
  ek_ui_nav_begin(ui);

  // The root: the whole area, a column.
  ui->depth = 0;
  ui->order = 0;
  ui->built_count = 0;
  ui->item_count = 0;
  ui->nav_built = 0;
  ui->last_box = 0;
  ui->popup_building = 0;
  ui->popup_stack_depth = 0;
  ui->tab_bar_depth = 0;
  ui->tab_ended_count = 0;
  ui->form_depth = 0;
  ui->card_depth = 0;
  ui->table_depth = 0;
  ui->window_depth = 0;
  ui->menu_bar = 0;
  ui->tree_depth = 0;
  ui->drop_node = -1;
  ui->drop_tab_leaf = -1;
  ui->drop_cancel = false;
  ui->preview_window = 0;
  ui->root = ek_ui_alloc(ui, (ek_ui_key_t){0});
  ek_ui_box_t *root = ek_ui_at(ui, ui->root);
  root->desc = (ek_ui_box_desc_t){ .width = EK_UI_FIXED(ui->in.size.x), .height = EK_UI_FIXED(ui->in.size.y),
                                   .direction = EK_UI_COLUMN };
  root->last_frame = ui->frame_index;
  ui->stack[ui->depth] = ui->root;
  ui->seeds[ui->depth] = (ek_ui_key_t){0};
  ui->depth++;
  ui->built[ui->built_count++] = ui->root;
}

// Lengths from logical pixels to pixels.
static ek_ui_size_t ek_ui_size_scaled(ek_ui_size_t s, f32 k) {
  if (s.kind == EK_UI_SIZE_FIXED) s.value *= k;
  s.min *= k;
  s.max *= k;
  return s;
}

// In place (descriptions are ~220 bytes: copied once, into the box).
static void ek_ui_scale_desc(ek_ui_box_desc_t *d, f32 k) {
  if (d->scroll_x || d->scroll_y) d->clip = true;
  if (d->background.a || d->corners[0].a || d->corners[1].a || d->corners[2].a || d->corners[3].a) d->flags |= EK_UI_OPAQUE;
  if (k == 1.0f) return;
  ek_ui_box_desc_t s = *d;
  s.width = ek_ui_size_scaled(s.width, k);
  s.height = ek_ui_size_scaled(s.height, k);
  s.padding = (ek_ui_pad_t){ s.padding.left * k, s.padding.right * k, s.padding.top * k, s.padding.bottom * k };
  s.gap *= k;
  s.border_width *= k;
  s.radius *= k;
  for (u32 i = 0; i < 4; i++) s.radii[i] *= k;
  s.shadow *= k;
  s.blur *= k;
  s.floating.offset = (ek_vec2_t){ s.floating.offset.x * k, s.floating.offset.y * k };
  *d = s;
}

static void ek_ui_push(ek_ui_t *ui, u32 i, ek_ui_key_t seed) {
  EK_ASSERT(ui->depth < EK_UI_STACK && "ui boxes nested too deep");
  if (ui->depth < EK_UI_STACK) {
    ui->stack[ui->depth] = i;
    ui->seeds[ui->depth] = seed.v ? seed : ui->seeds[ui->depth - 1u];
    ui->depth++;
  }
}

// A box with a key made by the caller (popups, windows: global keys).
static ek_ui_box_t *ek_ui_box_begin_key(ek_ui_t *ui, ek_ui_key_t key, sp_str_t name, const ek_ui_box_desc_t *desc) {
  EK_ASSERT(ui->depth && "ek_ui_box_begin outside a frame");
  u32 parent = ui->stack[ui->depth - 1u];
  u32 i = key.v ? ek_ui_find(ui, key) : 0u;
  if (i && ui->boxes[i].last_frame == ui->frame_index) {
    // The same key twice in a frame: the second keeps no state.
    if (!ui->boxes[i].warned) {
      ui->boxes[i].warned = true;
      EK_LOG(EK_LOG_WARN, "ui", "two boxes with the key \"{}\" in one parent: tell them apart with \"##\"", sp_fmt_str(name));
    }
    key = (ek_ui_key_t){0};
    i = 0;
  }
  bool fresh = !i;
  if (!i) i = ek_ui_alloc(ui, key);
  ek_ui_box_t *b = ek_ui_at(ui, i);
  if (i) {
    b->frames = b->last_frame + 1u == ui->frame_index ? b->frames + 1u : 1u;
    b->last_frame = ui->frame_index;
    if (fresh) b->frames = 1;
    b->parent = parent;
    b->first = b->last = b->next = 0;
    b->order = ui->order++;
    b->is_text = false;
    b->text = (sp_str_t){0};
    b->theme = ui->theme_top;
    b->desc = *desc;
    ek_ui_scale_desc(&b->desc, ui->in.scale);
    if (ek_ui_is_disabled(ui)) b->desc.flags |= EK_UI_DISABLED;
    ek_ui_box_t *p = ek_ui_at(ui, parent);
    if (p->last) ek_ui_at(ui, p->last)->next = i;
    else p->first = i;
    p->last = i;
    if (ui->built_count < EK_UI_MAX_BOXES) ui->built[ui->built_count++] = i;
    if (key.v && key.v == ui->nav.v) ui->nav_built = b->order + 1u;
    if (ui->popup_building && (b->desc.flags & EK_UI_NAV) && key.v && !ui->popup_nav_first[ui->popup_building - 1u].v) {
      ui->popup_nav_first[ui->popup_building - 1u] = key;
    }
    // Animations step toward this frame's state.
    bool nav = key.v && ui->nav.v == key.v && ui->nav_visible;
    f32 hot = key.v && (ui->hot.v == key.v || nav) ? 1.0f : 0.0f, active = key.v && ui->active.v == key.v ? 1.0f : 0.0f;
    f32 focus = key.v && (ui->focus.v == key.v || nav) ? 1.0f : 0.0f;
    if (b->frames <= 1) b->hot = b->active = b->focus = b->open_t = 0.0f;
    // Hover fades both ways; a press shows at once and fades after the
    // release; focus is instant (raddebugger's timing).
    b->hot += (hot - b->hot) * ui->rate;
    if (ek_absf(hot - b->hot) < 0.005f) b->hot = hot;
    b->active = active > 0.0f ? 1.0f : b->active * (1.0f - ui->rate);
    if (b->active < 0.005f) b->active = 0.0f;
    b->focus = focus;
    if (b->desc.flags & EK_UI_POP_IN) {
      b->open_t += (1.0f - b->open_t) * ui->rate_fast;
      if (b->open_t > 0.995f) b->open_t = 1.0f;
    }
    ui->last_box = i;
  } else {
    *b = (ek_ui_box_t){0}; // the sink: built into, never laid out
    b->desc = *desc;
    ek_ui_scale_desc(&b->desc, ui->in.scale);
  }
  ek_ui_push(ui, i, key);
  return b;
}

ek_ui_box_t *ek_ui_box_begin(ek_ui_t *ui, sp_str_t key_string, const ek_ui_box_desc_t *desc) {
  return ek_ui_box_begin_key(ui, ek_ui_key(ui, key_string), key_string, desc);
}

void ek_ui_box_end(ek_ui_t *ui) {
  EK_ASSERT(ui->depth > 1 && "ek_ui_box_end without a begin");
  if (ui->depth > 1) ui->depth--;
}

void ek_ui_parent_push(ek_ui_t *ui, ek_ui_box_t *box) {
  u32 i = box && box >= ui->boxes && box <= ui->boxes + EK_UI_MAX_BOXES ? (u32)(box - ui->boxes) : 0u;
  ek_ui_push(ui, i, box ? box->key : (ek_ui_key_t){0});
}

void ek_ui_parent_pop(ek_ui_t *ui) {
  ek_ui_box_end(ui);
}

ek_ui_box_t *ek_ui_last(ek_ui_t *ui) {
  return ek_ui_at(ui, ui->last_box);
}

static ek_ui_text_style_t ek_ui_text_resolve(ek_ui_t *ui, const ek_ui_text_style_t *s) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_text_style_t r = s ? *s : (ek_ui_text_style_t){0};
  if (!r.font.v) r.font = t->font;
  if (r.size <= 0.0f) r.size = t->font_size;
  r.size *= ui->in.scale;
  if (!(r.color.r | r.color.g | r.color.b | r.color.a)) r.color = t->text;
  return r;
}

// A box's text: copied into the frame and hashed once (the layout measures it
// up to three times: one line, the longest word, wrapped).
static void ek_ui_box_set_text(ek_ui_t *ui, ek_ui_box_t *b, sp_str_t text) {
  b->is_text = true;
  b->text = (sp_str_t){ ek_arena_cstr(ui->frame, text), text.len };
  u64 h = 14695981039346656037ull;
  bool breaks = false;
  for (u32 i = 0; i < text.len; i++) {
    h = (h ^ (u8)text.data[i]) * 1099511628211ull;
    breaks |= text.data[i] == ' ' || text.data[i] == '\n';
  }
  b->text_hash = h ? h : 1u;
  b->text_breaks = breaks;
}

ek_ui_box_t *ek_ui_text_box(ek_ui_t *ui, sp_str_t key, sp_str_t text, const ek_ui_text_style_t *style,
                            const ek_ui_box_desc_t *desc) {
  const ek_ui_box_desc_t zero = {0};
  ek_ui_box_t *b = ek_ui_box_begin(ui, key, desc ? desc : &zero);
  if (!b->desc.kind) b->desc.kind = EK_UI_KIND_LABEL;
  ek_ui_box_set_text(ui, b, text);
  b->text_style = ek_ui_text_resolve(ui, style);
  ek_ui_box_end(ui);
  return b;
}

ek_ui_box_state_t ek_ui_box_state(ek_ui_box_t *b) {
  return (ek_ui_box_state_t){ .key = b->key, .rect = b->rect, .hot = b->hot, .active = b->active, .focus = b->focus,
                              .scroll = b->scroll, .content = b->content, .frames = b->frames };
}

ek_ui_box_desc_t *ek_ui_box_desc(ek_ui_box_t *b) {
  return &b->desc;
}

void ek_ui_scroll_to(ek_ui_box_t *b, ek_vec2_t offset) {
  b->scroll_target = offset;
}

f32 ek_ui_animate(ek_ui_t *ui, ek_ui_box_t *b, f32 target) {
  if (b->frames <= 1) b->anim = target; // no fade in on the first frame
  b->anim += (target - b->anim) * ui->rate;
  if (ek_absf(target - b->anim) < 1e-3f) b->anim = target;
  return b->anim;
}

ek_ui_signal_t ek_ui_signal(ek_ui_t *ui, ek_ui_box_t *b) {
  ek_ui_signal_t s = { .box = b };
  ek_ui_key_t key = b->key;
  if (!key.v || (b->desc.flags & EK_UI_DISABLED)) return s;
  ui->popup_opener = key;
  const ek_ui_input_t *in = &ui->in;
  s.hovered = ui->hot.v == key.v;
  bool held = ui->active.v == key.v;
  bool nav = ui->nav.v == key.v && ui->nav_visible;
  s.pressed = (held && in->mouse_pressed[0]) || (nav && ui->nav_activate);
  s.down = held && in->mouse_down[0];
  s.released = held && in->mouse_released[0];
  s.clicked = (s.released && s.hovered) || (nav && ui->nav_activate);
  s.right_clicked = s.hovered && in->mouse_pressed[1];
  s.focused = ui->focus.v == key.v || nav;
  if (s.down && !s.pressed) s.drag = (ek_vec2_t){ in->mouse.x - ui->prev_mouse.x, in->mouse.y - ui->prev_mouse.y };
  s.mouse = (ek_vec2_t){ in->mouse.x - b->rect.x, in->mouse.y - b->rect.y };
  if (s.released && s.hovered) {
    s.double_clicked = ui->last_click.v == key.v && ui->time - ui->last_click_time < 0.35;
    ui->last_click = s.double_clicked ? (ek_ui_key_t){0} : key;
    ui->last_click_time = ui->time;
  }
  return s;
}

// ---------------------------------------------------------------------------
// Navigation: the focus moves over last layout's stops, from the keyboard or
// a gamepad (the host turns both into EK_UI_NAV_* bits, with repeats).

// The stop beyond `from` in direction (dx, dy): ahead of it, scored by the gap
// along the direction plus twice the offset across it (stops in line win).
static s32 ek_ui_nav_pick(const ek_ui_nav_t *navs, u32 n, ek_ui_key_t group, ek_rect_t from, f32 dx, f32 dy, u64 skip) {
  f32 cx = from.x + from.width * 0.5f, cy = from.y + from.height * 0.5f;
  s32 best = -1;
  f32 best_score = 1e30f;
  for (u32 i = 0; i < n; i++) {
    const ek_ui_nav_t *v = &navs[i];
    if (v->key.v == skip || v->group.v != group.v) continue;
    ek_rect_t r = v->rect;
    f32 rcx = r.x + r.width * 0.5f, rcy = r.y + r.height * 0.5f;
    f32 along, across;
    if (dx != 0.0f) {
      if ((rcx - cx) * dx <= 1.0f) continue; // must be ahead
      along = EK_MAX(dx > 0.0f ? r.x - (from.x + from.width) : from.x - (r.x + r.width), 0.0f);
      across = EK_MAX(EK_MAX(r.y - (from.y + from.height), from.y - (r.y + r.height)), 0.0f);
      if (across == 0.0f) across = ek_absf(rcy - cy) * 0.05f;
    } else {
      if ((rcy - cy) * dy <= 1.0f) continue;
      along = EK_MAX(dy > 0.0f ? r.y - (from.y + from.height) : from.y - (r.y + r.height), 0.0f);
      across = EK_MAX(EK_MAX(r.x - (from.x + from.width), from.x - (r.x + r.width)), 0.0f);
      if (across == 0.0f) across = ek_absf(rcx - cx) * 0.05f;
    }
    f32 score = along + 3.0f * across;
    if (score < best_score) {
      best_score = score;
      best = (s32)i;
    }
  }
  return best;
}

static void ek_ui_nav_begin(ek_ui_t *ui) {
  u32 nav = ui->in.nav;
  ui->nav_activate = false;
  ui->nav_moved = false;
  ui->cancel_used = false;
  if (ui->in.nav_gamepad && !ui->nav_gamepad_on) nav = 0;
  if (!nav) return;
  // The on-screen keyboard: navigation moves over its keys; cancel closes it.
  if (ui->osk_open && (nav & EK_UI_NAV_CANCEL)) {
    ui->cancel_used = true;
    ui->osk_open = false;
    ui->nav = ui->osk_field;
    ui->focus = (ek_ui_key_t){0};
    ui->nav_visible = true;
    return;
  }
  // Editing text: the keys are the field's; cancel (Escape) leaves it. In a
  // one-line field Tab moves on (and edits the next field: forms fill from the
  // keyboard); a text area keeps it (it indents).
  bool from_field = false;
  if (ui->focus.v && !ui->osk_open) {
    if (nav & EK_UI_NAV_CANCEL) {
      ui->cancel_used = true;
      ui->nav = ui->focus;
      ui->focus = (ek_ui_key_t){0};
      ui->nav_visible = true;
      return;
    }
    u32 f = ek_ui_find(ui, ui->focus);
    if (!(nav & (EK_UI_NAV_NEXT | EK_UI_NAV_PREV)) || !f || (ui->boxes[f].desc.flags & EK_UI_MULTILINE)) return;
    nav &= EK_UI_NAV_NEXT | EK_UI_NAV_PREV;
    ui->nav = ui->focus;
    ui->focus = (ek_ui_key_t){0};
    ui->nav_visible = true;
    from_field = true;
  }
  const ek_ui_nav_t *navs = ui->navs[ui->hit_cur];
  u32 n = ui->nav_count[ui->hit_cur];
  if (!n && !ui->popup_count) return; // nothing to navigate: the game keeps its keys and pads
  // Cancel closes the innermost popup, and the focus goes back to its opener.
  if ((nav & EK_UI_NAV_CANCEL) && ui->popup_count) {
    ui->cancel_used = true;
    ek_ui_key_t back = ui->popups[ui->popup_count - 1u].nav_back;
    ek_ui_popup_close_from(ui, ui->popup_count - 1u);
    if (back.v) ui->nav = back;
    ui->nav_visible = true;
    return;
  }
  if ((nav & EK_UI_NAV_CANCEL) && !(nav & ~(u32)EK_UI_NAV_CANCEL)) {
    ui->nav_visible = false; // Escape with nothing open: the ring goes
    return;
  }
  // The group navigation stays in: the innermost popup's if one is open, else the focus's.
  s32 cur = -1;
  for (u32 i = 0; i < n; i++) {
    if (navs[i].key.v == ui->nav.v) cur = (s32)i;
  }
  ek_ui_key_t group = ui->popup_count ? ui->popups[ui->popup_count - 1u].key : (cur >= 0 ? navs[cur].group : (ek_ui_key_t){0});
  if (cur >= 0 && navs[cur].group.v != group.v) cur = -1; // a popup opened: into it
  bool was_visible = ui->nav_visible;
  ui->nav_visible = true;
  if (cur < 0) { // nothing focused (or it went away): the first stop of the group
    for (u32 i = 0; i < n; i++) {
      if (navs[i].group.v == group.v) {
        ui->nav = navs[i].key;
        ui->nav_moved = true;
        break;
      }
    }
    return;
  }
  u32 moves = EK_UI_NAV_UP | EK_UI_NAV_DOWN | EK_UI_NAV_LEFT | EK_UI_NAV_RIGHT | EK_UI_NAV_NEXT | EK_UI_NAV_PREV;
  if (!was_visible && (nav & moves)) return; // the first key shows where the focus is
  if (nav & EK_UI_NAV_ACTIVATE) ui->nav_activate = true;
  s32 next = -1;
  if (nav & (EK_UI_NAV_NEXT | EK_UI_NAV_PREV)) { // Tab: the list's order, wrapping inside the group
    s64 step = (nav & EK_UI_NAV_PREV) ? -1 : 1;
    for (u32 k = 1; k <= n && next < 0; k++) {
      s64 j = ((s64)cur + step * (s64)k + (s64)n * 2) % (s64)n;
      if (navs[j].group.v == group.v) next = (s32)j;
    }
  } else {
    bool keeps_x = (navs[cur].flags & EK_UI_NAV_KEEPS_X) != 0;
    f32 dx = (nav & EK_UI_NAV_LEFT) && !keeps_x ? -1.0f : (nav & EK_UI_NAV_RIGHT) && !keeps_x ? 1.0f : 0.0f;
    f32 dy = (nav & EK_UI_NAV_UP) ? -1.0f : (nav & EK_UI_NAV_DOWN) ? 1.0f : 0.0f;
    if (dy != 0.0f) next = ek_ui_nav_pick(navs, n, group, navs[cur].rect, 0.0f, dy, ui->nav.v);
    else if (dx != 0.0f) next = ek_ui_nav_pick(navs, n, group, navs[cur].rect, dx, 0.0f, ui->nav.v);
  }
  if (next >= 0) {
    ui->nav = navs[next].key;
    ui->nav_moved = true;
    if (from_field && (navs[next].flags & EK_UI_TEXT_INPUT)) { // from a field to a field: go on typing there
      ui->focus = navs[next].key;
      ui->caret_reset = true;
    }
  }
}

// Navigation bits a nav-focused widget may take for itself this frame (a slider's left and right).
static u32 ek_ui_nav_keys(ek_ui_t *ui, ek_ui_box_t *b) {
  return b->key.v && b->key.v == ui->nav.v && ui->nav_visible && !ui->focus.v ? ui->in.nav : 0u;
}

// Moves the navigation focus to a box (a popup's first item, a dialog's button).
static void ek_ui_nav_set(ek_ui_t *ui, ek_ui_key_t key) {
  ui->nav = key;
  ui->nav_moved = true;
}

void ek_ui_set_focus(ek_ui_t *ui, ek_ui_box_t *box) {
  if (!box || !box->key.v) return;
  ek_ui_nav_set(ui, box->key);
  ui->nav_visible = true;
}

// ---------------------------------------------------------------------------
// Popups' state (the widgets are in ek_ui_popup.c)

static void ek_ui_popup_close_from(ek_ui_t *ui, u32 index) {
  if (index < ui->popup_count) ui->popup_count = index;
}

// A press: popups the press isn't in (or on their opener) close.
static void ek_ui_popups_press(ek_ui_t *ui, ek_ui_key_t pressed_on) {
  u32 keep = 0;
  for (u32 i = 0; i < ui->popup_count; i++) {
    const ek_ui_popup_state_t *p = &ui->popups[i];
    if (ek_ui_inside(p->rect, ui->in.mouse) || (pressed_on.v && pressed_on.v == p->opener.v)) keep = i + 1u;
  }
  // A modal keeps itself (and what's under it can't be reached).
  for (u32 i = keep; i < ui->popup_count; i++) {
    if (ui->popups[i].at.modal) {
      keep = i + 1u;
      if (!ek_ui_inside(ui->popups[i].rect, ui->in.mouse)) ui->active = (ek_ui_key_t){0};
    }
  }
  ek_ui_popup_close_from(ui, keep);
}

// ---------------------------------------------------------------------------
// Layout (per axis: 0 is x, 1 is y)

static ek_vec2_t ek_ui_measure_hashed(ek_ui_t *ui, u64 h, sp_str_t text, ek_font_t font, f32 size, f32 wrap) {
  if (!ui->host.measure || !text.len) {
    f32 lh = ui->host.line_height ? ui->host.line_height(ui->host.user, font, size) : size * 1.3f;
    return (ek_vec2_t){ 0.0f, lh };
  }
  u64 slot_key = h ^ ((u64)font.v * 0x9E3779B97F4A7C15ull);
  u32 slot = (u32)((slot_key ^ (u64)(u32)(size * 64.0f) ^ ((u64)(u32)(wrap * 4.0f) << 20)) & (EK_UI_MEASURE_SLOTS - 1u));
  ek_ui_measure_entry_t *m = &ui->measures[slot];
  if (m->frame && m->hash == h && m->font == font.v && m->size == size && m->wrap == wrap) {
    m->frame = ui->frame_index;
    return m->result;
  }
  ek_vec2_t r = ui->host.measure(ui->host.user, text, font, size, wrap);
  *m = (ek_ui_measure_entry_t){ .hash = h, .font = font.v, .size = size, .wrap = wrap, .result = r, .frame = ui->frame_index };
  return r;
}

static ek_vec2_t ek_ui_measure(ek_ui_t *ui, sp_str_t text, ek_font_t font, f32 size, f32 wrap) {
  return ek_ui_measure_hashed(ui, ek_ui_hash(0, text), text, font, size, wrap);
}

// A text box's size, wrapped at wrap (0: one line, kept from the fit pass).
static ek_vec2_t ek_ui_measure_box(ek_ui_t *ui, const ek_ui_box_t *b, f32 wrap) {
  return ek_ui_measure_hashed(ui, b->text_hash, b->text, b->text_style.font, b->text_style.size, wrap);
}

static f32 ek_ui_line_height(ek_ui_t *ui, ek_font_t font, f32 size) {
  return ui->host.line_height ? ui->host.line_height(ui->host.user, font, size) : size * 1.3f;
}

static f32 ek_ui_pad_along(const ek_ui_pad_t *p, u32 axis) {
  return axis ? p->top + p->bottom : p->left + p->right;
}

static f32 ek_ui_clamp_size(const ek_ui_size_t *s, f32 v) {
  v = EK_MAX(v, s->min);
  if (s->max > 0.0f) v = EK_MIN(v, s->max);
  return EK_MAX(v, 0.0f);
}

static bool ek_ui_floating(const ek_ui_box_t *b) {
  return b->desc.floating.kind != EK_UI_FLOAT_NONE;
}

static const ek_ui_size_t *ek_ui_size_of(const ek_ui_box_t *b, u32 axis) {
  return axis ? &b->desc.height : &b->desc.width;
}

// Bottom up: what each box would like (pref) and the least it can take (min).
// The tree is built parents first, so walking the build list backwards visits
// children before parents.
static void ek_ui_fit(ek_ui_t *ui, u32 axis) {
  for (u32 n = ui->built_count; n-- > 0;) {
    ek_ui_box_t *b = ek_ui_at(ui, ui->built[n]);
    const ek_ui_size_t *s = ek_ui_size_of(b, axis);
    f32 pad = ek_ui_pad_along(&b->desc.padding, axis);
    f32 pref, min;
    if (b->is_text) {
      if (axis == 0) {
        b->text_line = ek_ui_measure_box(ui, b, 0.0f);
        pref = b->text_line.x;
        // The least: its longest word (wrapped at 1 pixel), unless it can't wrap.
        min = (b->desc.flags & EK_UI_ELLIPSIS) ? 0.0f
            : (b->desc.flags & EK_UI_NO_WRAP) || !b->text_breaks ? pref : ek_ui_measure_box(ui, b, 1.0f).x;
      } else {
        pref = min = b->text_h;
      }
      pref += pad;
      min += pad;
      for (u32 g = 0; b->desc.same_width && axis == 0 && g < ui->same_count; g++) {
        if (ui->same_id[g] == b->desc.same_width) pref = min = ui->same_w[g];
      }
    } else {
      bool along = (u32)b->desc.direction == axis;
      f32 sum = 0.0f, sum_min = 0.0f, most = 0.0f, most_min = 0.0f;
      u32 count = 0;
      for (u32 c = b->first; c; c = ek_ui_at(ui, c)->next) {
        ek_ui_box_t *k = ek_ui_at(ui, c);
        if (ek_ui_floating(k)) continue;
        sum += k->pref[axis];
        sum_min += k->min[axis];
        most = EK_MAX(most, k->pref[axis]);
        most_min = EK_MAX(most_min, k->min[axis]);
        count++;
      }
      f32 gaps = count > 1 ? b->desc.gap * (f32)(count - 1u) : 0.0f;
      pref = (along ? sum + gaps : most) + pad;
      min = (along ? sum_min + gaps : most_min) + pad;
      // Scrolling boxes don't grow with what they scroll, and clipping boxes
      // (panels, windows' content) may get smaller than what's in them: it is
      // cut at their edge, never pushed out over their neighbours (raddebugger's
      // panels shrink to 50 px whatever they hold).
      if ((axis == 0 && b->desc.scroll_x) || (axis == 1 && b->desc.scroll_y) || b->desc.clip) min = pad;
    }
    switch (s->kind) {
      case EK_UI_SIZE_FIXED: pref = min = s->value; break;
      case EK_UI_SIZE_PERCENT: pref = min = 0.0f; break; // the parent decides
      case EK_UI_SIZE_FIT:
      case EK_UI_SIZE_GROW: break;
    }
    b->pref[axis] = ek_ui_clamp_size(s, pref);
    b->min[axis] = EK_MIN(ek_ui_clamp_size(s, min), b->pref[axis]);
  }
}

static bool ek_ui_can_change(ek_ui_box_t *k, u32 axis, bool grow) {
  const ek_ui_size_t *s = ek_ui_size_of(k, axis);
  return grow ? s->kind == EK_UI_SIZE_GROW && (s->max <= 0.0f || k->size_px[axis] < s->max - 0.01f)
              : s->kind != EK_UI_SIZE_FIXED && k->size_px[axis] > k->min[axis] + 0.01f;
}

// Top down: sizes for b's children along axis, from b's own size.
static void ek_ui_distribute(ek_ui_t *ui, ek_ui_box_t *b, u32 axis) {
  f32 content = EK_MAX(b->size_px[axis] - ek_ui_pad_along(&b->desc.padding, axis), 0.0f);
  bool along = (u32)b->desc.direction == axis;
  bool scrolls = axis ? b->desc.scroll_y : b->desc.scroll_x;
  if (along) {
    f32 used = 0.0f;
    u32 count = 0;
    for (u32 c = b->first; c; c = ek_ui_at(ui, c)->next) {
      ek_ui_box_t *k = ek_ui_at(ui, c);
      if (ek_ui_floating(k)) continue;
      const ek_ui_size_t *s = ek_ui_size_of(k, axis);
      k->size_px[axis] = s->kind == EK_UI_SIZE_PERCENT ? ek_ui_clamp_size(s, content * s->value) : k->pref[axis];
      used += k->size_px[axis];
      count++;
    }
    used += count > 1 ? b->desc.gap * (f32)(count - 1u) : 0.0f;
    f32 left = content - used;
    // Growing: the smallest growers first, until they are even (clay's rule),
    // never past a max. Shrinking: the largest shrinkable first, never below a
    // min. A scrolling box never squeezes its children.
    for (u32 round = 0; round < 32 && ek_absf(left) > 0.01f; round++) {
      bool grow = left > 0.0f;
      if (!grow && scrolls) break;
      f32 first = grow ? 1e30f : -1e30f, second = first;
      u32 n = 0;
      for (u32 c = b->first; c; c = ek_ui_at(ui, c)->next) {
        ek_ui_box_t *k = ek_ui_at(ui, c);
        if (ek_ui_floating(k) || !ek_ui_can_change(k, axis, grow)) continue;
        f32 v = k->size_px[axis];
        if (grow ? v < first : v > first) {
          second = first;
          first = v;
        } else if (grow ? (v > first && v < second) : (v < first && v > second)) {
          second = v;
        }
      }
      for (u32 c = b->first; c; c = ek_ui_at(ui, c)->next) {
        ek_ui_box_t *k = ek_ui_at(ui, c);
        if (!ek_ui_floating(k) && ek_ui_can_change(k, axis, grow) && ek_absf(k->size_px[axis] - first) < 0.01f) n++;
      }
      if (!n) break;
      // Move the extreme ones toward the next size (or by an even share of what's left).
      f32 step = left / (f32)n;
      if (second < 1e29f && second > -1e29f) step = grow ? EK_MIN(step, second - first) : EK_MAX(step, second - first);
      for (u32 c = b->first; c; c = ek_ui_at(ui, c)->next) {
        ek_ui_box_t *k = ek_ui_at(ui, c);
        const ek_ui_size_t *s = ek_ui_size_of(k, axis);
        if (ek_ui_floating(k) || !ek_ui_can_change(k, axis, grow) || ek_absf(k->size_px[axis] - first) >= 0.01f) continue;
        f32 before = k->size_px[axis];
        f32 v = before + step;
        v = grow ? (s->max > 0.0f ? EK_MIN(v, s->max) : v) : EK_MAX(v, k->min[axis]);
        k->size_px[axis] = v;
        left -= v - before;
      }
    }
  } else {
    for (u32 c = b->first; c; c = ek_ui_at(ui, c)->next) {
      ek_ui_box_t *k = ek_ui_at(ui, c);
      if (ek_ui_floating(k)) continue;
      const ek_ui_size_t *s = ek_ui_size_of(k, axis);
      f32 v;
      switch (s->kind) {
        case EK_UI_SIZE_GROW: v = ek_ui_clamp_size(s, content); break;
        case EK_UI_SIZE_PERCENT: v = ek_ui_clamp_size(s, content * s->value); break;
        case EK_UI_SIZE_FIXED: v = k->pref[axis]; break;
        case EK_UI_SIZE_FIT:
        default: v = scrolls ? k->pref[axis] : EK_MAX(EK_MIN(k->pref[axis], content), k->min[axis]); break;
      }
      k->size_px[axis] = v;
    }
  }
  for (u32 c = b->first; c; c = ek_ui_at(ui, c)->next) {
    ek_ui_box_t *k = ek_ui_at(ui, c);
    if (!ek_ui_floating(k)) ek_ui_distribute(ui, k, axis);
  }
}

// A floating box's size along axis: its own (grow is fit), or a share of its target's.
static void ek_ui_float_size(ek_ui_t *ui, ek_ui_box_t *b, u32 axis) {
  const ek_ui_size_t *s = ek_ui_size_of(b, axis);
  ek_ui_box_t *target = b->desc.floating.kind == EK_UI_FLOAT_SCREEN ? ek_ui_at(ui, ui->root) : ek_ui_at(ui, b->parent);
  b->size_px[axis] = s->kind == EK_UI_SIZE_PERCENT ? ek_ui_clamp_size(s, target->size_px[axis] * s->value) : b->pref[axis];
  ek_ui_distribute(ui, b, axis);
}

static ek_vec2_t ek_ui_point(ek_ui_point_t p, f32 x, f32 y, f32 w, f32 h) {
  u32 i = (u32)p;
  return (ek_vec2_t){ x + w * 0.5f * (f32)(i % 3u), y + h * 0.5f * (f32)(i / 3u) };
}

// A box that slides: drawn on its way to its place (from it, the first frame).
static void ek_ui_place_animated(ek_ui_t *ui, ek_ui_box_t *k) {
  for (u32 a = 0; a < 2; a++) {
    if (!(k->desc.flags & (a ? EK_UI_ANIMATE_Y : EK_UI_ANIMATE_X)) || k->frames <= 1) {
      k->anim_at[a] = k->at[a];
      continue;
    }
    k->anim_at[a] += (k->at[a] - k->anim_at[a]) * ui->rate;
    if (ek_absf(k->anim_at[a] - k->at[a]) < 1.0f) k->anim_at[a] = k->at[a];
    k->at[a] = k->anim_at[a];
  }
}

// Positions b's children (b->at is set), and theirs.
static void ek_ui_place(ek_ui_t *ui, ek_ui_box_t *b) {
  const ek_ui_pad_t *pad = &b->desc.padding;
  f32 cx = b->at[0] + pad->left, cy = b->at[1] + pad->top;
  f32 cw = EK_MAX(b->size_px[0] - pad->left - pad->right, 0.0f), ch = EK_MAX(b->size_px[1] - pad->top - pad->bottom, 0.0f);
  u32 along = (u32)b->desc.direction;
  f32 extent = 0.0f, most = 0.0f;
  u32 count = 0;
  for (u32 c = b->first; c; c = ek_ui_at(ui, c)->next) {
    ek_ui_box_t *k = ek_ui_at(ui, c);
    if (ek_ui_floating(k)) continue;
    extent += k->size_px[along];
    most = EK_MAX(most, k->size_px[1u - along]);
    count++;
  }
  extent += count > 1 ? b->desc.gap * (f32)(count - 1u) : 0.0f;
  // Scrolling: the offset eases toward its target, kept inside the overflow.
  f32 ext_x = along == 0 ? extent : most, ext_y = along == 1 ? extent : most;
  b->content = (ek_vec2_t){ ext_x + pad->left + pad->right, ext_y + pad->top + pad->bottom };
  f32 over_x = EK_MAX(ext_x - cw, 0.0f), over_y = EK_MAX(ext_y - ch, 0.0f);
  b->scroll_target.x = b->desc.scroll_x ? EK_CLAMP(b->scroll_target.x, 0.0f, over_x) : 0.0f;
  b->scroll_target.y = b->desc.scroll_y ? EK_CLAMP(b->scroll_target.y, 0.0f, over_y) : 0.0f;
  b->scroll.x += (b->scroll_target.x - b->scroll.x) * ui->ease;
  b->scroll.y += (b->scroll_target.y - b->scroll.y) * ui->ease;
  if (ek_absf(b->scroll.x - b->scroll_target.x) < 0.25f) b->scroll.x = b->scroll_target.x;
  if (ek_absf(b->scroll.y - b->scroll_target.y) < 0.25f) b->scroll.y = b->scroll_target.y;
  // Along: aligned when there is room; across: each child aligned.
  f32 room = (along == 0 ? cw : ch) - extent;
  ek_ui_align_t align_along = along == 0 ? b->desc.align_x : b->desc.align_y;
  ek_ui_align_t align_across = along == 0 ? b->desc.align_y : b->desc.align_x;
  f32 pos = room > 0.0f ? room * 0.5f * (f32)align_along : 0.0f;
  f32 across_size = along == 0 ? ch : cw;
  for (u32 c = b->first; c; c = ek_ui_at(ui, c)->next) {
    ek_ui_box_t *k = ek_ui_at(ui, c);
    if (ek_ui_floating(k)) continue;
    f32 slack = across_size - k->size_px[1u - along];
    f32 off = slack > 0.0f ? slack * 0.5f * (f32)align_across : 0.0f;
    if (along == 0) {
      k->at[0] = cx + pos - b->scroll.x;
      k->at[1] = cy + off - b->scroll.y;
    } else {
      k->at[0] = cx + off - b->scroll.x;
      k->at[1] = cy + pos - b->scroll.y;
    }
    pos += k->size_px[along] + b->desc.gap;
    if (k->desc.flags & (EK_UI_ANIMATE_X | EK_UI_ANIMATE_Y)) ek_ui_place_animated(ui, k);
    ek_ui_place(ui, k);
  }
}

static ek_rect_t ek_ui_intersect(ek_rect_t a, ek_rect_t b) {
  f32 x0 = EK_MAX(a.x, b.x), y0 = EK_MAX(a.y, b.y);
  f32 x1 = EK_MIN(a.x + a.width, b.x + b.width), y1 = EK_MIN(a.y + a.height, b.y + b.height);
  return (ek_rect_t){ x0, y0, EK_MAX(x1 - x0, 0.0f), EK_MAX(y1 - y0, 0.0f) };
}

// Whole pixels: edges round, so neighbours share them.
static ek_rect_t ek_ui_snap(const ek_ui_box_t *b) {
  f32 x0 = ek_floorf(b->at[0] + 0.5f), y0 = ek_floorf(b->at[1] + 0.5f);
  f32 x1 = ek_floorf(b->at[0] + b->size_px[0] + 0.5f), y1 = ek_floorf(b->at[1] + b->size_px[1] + 0.5f);
  return (ek_rect_t){ x0, y0, x1 - x0, y1 - y0 };
}

// Draw items, hits and navigation stops for b and its flow children,
// pre-order; floating children wait for their turn (collected by the caller).
// Inside a clickable box, plain children don't take the mouse from it (a
// checkbox's square).
// A pop-in's look for its subtree: faded and grown from 90% about its top left.
static void ek_ui_fx_enter(ek_ui_t *ui, const ek_ui_box_t *b) {
  if (!(b->desc.flags & EK_UI_POP_IN)) return;
  ui->fx_alpha = b->open_t * (1.0f - 0.45f * b->lift_t); // a dragged window: fainter, so what's under shows
  ui->fx_scale = 1.0f - 0.1f * (1.0f - b->open_t) - 0.02f * b->lift_t;
  ui->fx_pivot = (ek_vec2_t){ b->rect.x, b->rect.y };
}

static ek_rect_t ek_ui_fx_rect(const ek_ui_t *ui, ek_rect_t r) {
  if (ui->fx_scale == 1.0f) return r;
  f32 k = ui->fx_scale;
  return (ek_rect_t){ ui->fx_pivot.x + (r.x - ui->fx_pivot.x) * k, ui->fx_pivot.y + (r.y - ui->fx_pivot.y) * k, r.width * k, r.height * k };
}

static void ek_ui_emit(ek_ui_t *ui, u32 i, ek_rect_t clip, bool in_clickable, ek_ui_key_t group) {
  ek_ui_box_t *b = ek_ui_at(ui, i);
  ek_rect_t rect = ek_ui_snap(b);
  b->rect = rect;
  f32 fx_alpha = ui->fx_alpha, fx_scale = ui->fx_scale;
  ek_vec2_t fx_pivot = ui->fx_pivot;
  ek_ui_fx_enter(ui, b);
  bool nav_ring = b->key.v && b->key.v == ui->nav.v && ui->nav_visible && !ui->focus.v;
  if (ui->item_count < EK_UI_MAX_BOXES && i != ui->root) {
    ui->items[ui->item_count++] = (ek_ui_draw_item_t){
      .box = b, .kind = b->desc.kind, .rect = rect, .clip = clip, .desc = &b->desc, .text = b->text,
      .text_style = b->text_style, .wrap = b->wrap, .hot = b->hot, .active = b->active, .focus = b->focus,
      .nav_focus = nav_ring, .selected = (b->desc.flags & EK_UI_SELECTED) != 0,
      .disabled = (b->desc.flags & EK_UI_DISABLED) != 0, .theme = &ui->themes[b->theme], .scale = ui->in.scale,
      .mouse = ui->in.mouse, .alpha = ui->fx_alpha,
    };
    if (ui->fx_scale != 1.0f) {
      ek_ui_draw_item_t *it = &ui->items[ui->item_count - 1u];
      it->rect = ek_ui_fx_rect(ui, it->rect);
      it->clip = ek_ui_fx_rect(ui, it->clip);
    }
  }
  if (b->desc.flags & EK_UI_NAV_GROUP) group = b->key;
  ek_rect_t visible = ek_ui_intersect(rect, clip);
  bool shown = visible.width > 0.0f && visible.height > 0.0f;
  u32 flags = b->desc.flags | (b->desc.scroll_x ? EK_UI_HIT_SCROLL_X : 0u) | (b->desc.scroll_y ? EK_UI_HIT_SCROLL_Y : 0u);
  if (flags & EK_UI_NO_HIT) flags &= ~(u32)(EK_UI_CLICKABLE | EK_UI_OPAQUE | EK_UI_TEXT_INPUT | EK_UI_NAV);
  if (b->desc.flags & EK_UI_DISABLED) flags &= ~(u32)(EK_UI_CLICKABLE | EK_UI_TEXT_INPUT | EK_UI_NAV);
  u32 next = ui->hit_cur ^ 1u;
  if (b->key.v && (flags & (EK_UI_CLICKABLE | EK_UI_OPAQUE | EK_UI_TEXT_INPUT | EK_UI_HIT_SCROLL_X | EK_UI_HIT_SCROLL_Y)) && shown) {
    if (ui->hit_count[next] < EK_UI_MAX_BOXES) {
      ui->hits[next][ui->hit_count[next]++] = (ek_ui_hit_t){ b->key, visible, flags, b->desc.cursor };
    }
  } else if (!b->key.v && !in_clickable && (flags & EK_UI_OPAQUE) && shown) {
    // Unkeyed panels still take the mouse from the game.
    if (ui->hit_count[next] < EK_UI_MAX_BOXES) ui->hits[next][ui->hit_count[next]++] = (ek_ui_hit_t){ b->key, visible, EK_UI_OPAQUE, 0 };
  }
  if (b->key.v && (flags & EK_UI_NAV) && shown && ui->nav_count[next] < EK_UI_MAX_BOXES) {
    ui->navs[next][ui->nav_count[next]++] = (ek_ui_nav_t){ b->key, visible, group, flags };
  }
  ek_rect_t inner = b->desc.clip ? ek_ui_intersect(clip, rect) : clip;
  bool clickable = in_clickable || (b->key.v && (b->desc.flags & EK_UI_CLICKABLE));
  for (u32 c = b->first; c; c = ek_ui_at(ui, c)->next) {
    if (!ek_ui_floating(ek_ui_at(ui, c))) ek_ui_emit(ui, c, inner, clickable, group);
  }
  ui->fx_alpha = fx_alpha;
  ui->fx_scale = fx_scale;
  ui->fx_pivot = fx_pivot;
}

// After layout: the navigation focus scrolls into view in every scrolling box around it.
static void ek_ui_nav_scroll(ek_ui_t *ui) {
  if (!ui->nav_moved || !ui->nav.v) return;
  u32 i = ek_ui_find(ui, ui->nav);
  if (!i || ui->boxes[i].last_frame != ui->frame_index) return;
  ek_rect_t r = ui->boxes[i].rect;
  f32 margin = 8.0f * ui->in.scale;
  for (u32 p = ui->boxes[i].parent; p; p = ui->boxes[p].parent) {
    ek_ui_box_t *s = &ui->boxes[p];
    if (!(s->desc.scroll_x || s->desc.scroll_y)) continue;
    ek_rect_t v = s->rect;
    if (s->desc.scroll_y) {
      if (r.y < v.y + margin) s->scroll_target.y -= v.y + margin - r.y;
      else if (r.y + r.height > v.y + v.height - margin) s->scroll_target.y += r.y + r.height - (v.y + v.height - margin);
    }
    if (s->desc.scroll_x) {
      if (r.x < v.x + margin) s->scroll_target.x -= v.x + margin - r.x;
      else if (r.x + r.width > v.x + v.width - margin) s->scroll_target.x += r.x + r.width - (v.x + v.width - margin);
    }
  }
}

static void ek_ui_dock_frame_end(ek_ui_t *ui); // ek_ui_window.c
static void ek_ui_tabs_frame_end(ek_ui_t *ui);  // ek_ui_window.c

static void ek_ui_keyboard_build(ek_ui_t *ui); // ek_ui_keyboard.c

// A one-line text cut to fit width pixels: the longest start of it (whole
// characters, trailing spaces dropped) that fits with "…" after it, found by
// a binary search measured through the host. Nothing fits: no text.
static void ek_ui_ellipsize(ek_ui_t *ui, ek_ui_box_t *b, f32 width) {
  if (b->text_line.x <= width + 0.5f) return;
  const c8 *t = b->text.data;
  c8 buf[512];
  u32 len = EK_MIN(b->text.len, (u32)sizeof(buf) - 4u);
  u32 lo = 0, hi = len + 1u; // a start of lo bytes fits (0 always counts); hi doesn't
  ek_vec2_t lo_size = { 0, b->text_line.y };
  u32 lo_n = 0;
  while (hi - lo > 1u) {
    u32 mid = (lo + hi) / 2u;
    while (mid > lo && mid < len && ((u8)t[mid] & 0xC0u) == 0x80u) mid--;
    if (mid == lo) {
      mid = (lo + hi) / 2u + 1u;
      while (mid < hi && mid < len && ((u8)t[mid] & 0xC0u) == 0x80u) mid++;
      if (mid >= hi) break;
    }
    u32 n = mid;
    while (n > 0 && t[n - 1u] == ' ') n--;
    EK_MEM_COPY(buf, t, n);
    EK_MEM_COPY(buf + n, "\xE2\x80\xA6", 3);
    ek_vec2_t sz = ek_ui_measure(ui, (sp_str_t){ buf, n + 3u }, b->text_style.font, b->text_style.size, 0.0f);
    if (sz.x <= width + 0.5f) {
      lo = mid;
      lo_n = n;
      lo_size = sz;
    } else {
      hi = mid;
    }
  }
  if (!lo) {
    b->text = (sp_str_t){0};
    b->text_line = (ek_vec2_t){ 0, b->text_line.y };
    return;
  }
  EK_MEM_COPY(buf, t, lo_n);
  EK_MEM_COPY(buf + lo_n, "\xE2\x80\xA6", 3);
  ek_ui_box_set_text(ui, b, (sp_str_t){ buf, lo_n + 3u });
  b->text_line = lo_size;
}

void ek_ui_frame_end(ek_ui_t *ui) {
  EK_ASSERT(ui->depth == 1 && "ek_ui_box_begin without an end");
  ui->depth = 1;
  ek_ui_toasts_build(ui);
  ek_ui_keyboard_build(ui);
  ek_ui_box_t *root = ek_ui_at(ui, ui->root);
  // Label columns: each same_width group's widest text (padding included).
  ui->same_count = 0;
  for (u32 n = 0; n < ui->built_count; n++) {
    ek_ui_box_t *b = ek_ui_at(ui, ui->built[n]);
    if (!b->is_text || !b->desc.same_width) continue;
    b->text_line = ek_ui_measure_box(ui, b, 0.0f);
    f32 w = b->text_line.x + ek_ui_pad_along(&b->desc.padding, 0);
    u32 g = 0;
    while (g < ui->same_count && ui->same_id[g] != b->desc.same_width) g++;
    if (g == ui->same_count) {
      if (g == EK_UI_SAME_GROUPS) continue;
      ui->same_id[ui->same_count] = b->desc.same_width;
      ui->same_w[ui->same_count++] = 0.0f;
    }
    ui->same_w[g] = EK_MAX(ui->same_w[g], w);
  }
  // x: fit, the flow, then floating boxes in build order (parents first).
  ek_ui_fit(ui, 0);
  root->size_px[0] = ui->in.size.x;
  ek_ui_distribute(ui, root, 0);
  for (u32 n = 0; n < ui->built_count; n++) {
    ek_ui_box_t *b = ek_ui_at(ui, ui->built[n]);
    if (ek_ui_floating(b)) ek_ui_float_size(ui, b, 0);
  }
  // Text wraps at its final width (or is cut with "…"); then y.
  for (u32 n = 0; n < ui->built_count; n++) {
    ek_ui_box_t *b = ek_ui_at(ui, ui->built[n]);
    if (!b->is_text) continue;
    f32 w = EK_MAX(b->size_px[0] - ek_ui_pad_along(&b->desc.padding, 0), 1.0f);
    if (b->desc.flags & EK_UI_ELLIPSIS) ek_ui_ellipsize(ui, b, b->size_px[0] - ek_ui_pad_along(&b->desc.padding, 0));
    bool wrap = !(b->desc.flags & (EK_UI_NO_WRAP | EK_UI_ELLIPSIS)) && w + 0.5f < b->pref[0] - ek_ui_pad_along(&b->desc.padding, 0);
    b->wrap = wrap ? w : 0.0f;
    b->text_h = wrap ? ek_ui_measure_box(ui, b, b->wrap).y : b->text_line.y;
  }
  ek_ui_fit(ui, 1);
  root->size_px[1] = ui->in.size.y;
  ek_ui_distribute(ui, root, 1);
  for (u32 n = 0; n < ui->built_count; n++) {
    ek_ui_box_t *b = ek_ui_at(ui, ui->built[n]);
    if (ek_ui_floating(b)) ek_ui_float_size(ui, b, 1);
  }
  // Positions: the flow, then each floating box against its target.
  root->at[0] = root->at[1] = 0.0f;
  ek_ui_place(ui, root);
  for (u32 n = 0; n < ui->built_count; n++) {
    ek_ui_box_t *b = ek_ui_at(ui, ui->built[n]);
    if (!ek_ui_floating(b)) continue;
    ek_ui_box_t *t = b->desc.floating.kind == EK_UI_FLOAT_SCREEN ? root : ek_ui_at(ui, b->parent);
    ek_vec2_t to = ek_ui_point(b->desc.floating.to, t->at[0], t->at[1], t->size_px[0], t->size_px[1]);
    ek_vec2_t self = ek_ui_point(b->desc.floating.self, 0.0f, 0.0f, b->size_px[0], b->size_px[1]);
    b->at[0] = to.x - self.x + b->desc.floating.offset.x;
    b->at[1] = to.y - self.y + b->desc.floating.offset.y;
    ek_ui_place(ui, b);
  }
  // Draw order: the flow, then floating boxes by z (ties: build order), each with its flow subtree.
  u32 next = ui->hit_cur ^ 1u;
  ui->hit_count[next] = 0;
  ui->nav_count[next] = 0;
  ek_rect_t screen = { 0.0f, 0.0f, ui->in.size.x, ui->in.size.y };
  ui->fx_alpha = ui->fx_scale = 1.0f;
  ek_ui_emit(ui, ui->root, screen, false, (ek_ui_key_t){0});
  ek_temp_t scratch = ek_scratch_begin(ui->frame);
  u32 *floats = EK_PUSH_ARRAY(scratch.arena, u32, ui->built_count + 1u);
  u32 nf = 0;
  // A floating box's z adds to its floating ancestors' (a window's knobs stay
  // on its window when it is raised); built after them, it draws after them on ties.
  for (u32 n = 0; n < ui->built_count; n++) {
    ek_ui_box_t *b = ek_ui_at(ui, ui->built[n]);
    if (!ek_ui_floating(b)) continue;
    s32 base = 0;
    for (u32 p = b->parent; p; p = ek_ui_at(ui, p)->parent) {
      if (ek_ui_floating(ek_ui_at(ui, p))) {
        base = ek_ui_at(ui, p)->z;
        break;
      }
    }
    b->z = base + b->desc.floating.z;
    floats[nf++] = ui->built[n];
  }
  for (u32 a = 1; a < nf; a++) { // insertion sort by z: stable, and few floating boxes
    u32 v = floats[a];
    s32 z = ek_ui_at(ui, v)->z;
    u32 j = a;
    while (j > 0 && ek_ui_at(ui, floats[j - 1u])->z > z) {
      floats[j] = floats[j - 1u];
      j--;
    }
    floats[j] = v;
  }
  for (u32 a = 0; a < nf; a++) {
    // Clipped like their parent when it clips (a knob in a scrolling list), else by the screen.
    ek_ui_box_t *b = ek_ui_at(ui, floats[a]);
    ek_rect_t clip = screen;
    bool in_clickable = false; // a slider's knob belongs to its track
    ek_ui_key_t group = {0};
    bool past_float = false;
    for (u32 p = b->parent; p; p = ek_ui_at(ui, p)->parent) {
      ek_ui_box_t *q = ek_ui_at(ui, p);
      if (!past_float && q->key.v && (q->desc.flags & EK_UI_CLICKABLE)) in_clickable = true;
      if (!group.v && (q->desc.flags & EK_UI_NAV_GROUP)) group = q->key;
      if (ek_ui_floating(q)) past_float = true;
    }
    if (b->desc.floating.kind == EK_UI_FLOAT_PARENT) {
      for (u32 p = b->parent; p; p = ek_ui_at(ui, p)->parent) {
        ek_ui_box_t *q = ek_ui_at(ui, p);
        if (q->desc.clip) clip = ek_ui_intersect(clip, q->rect);
        if (ek_ui_floating(q)) break;
      }
    }
    // Inside a pop-in (a slider's knob in a popup): its look too.
    ui->fx_alpha = ui->fx_scale = 1.0f;
    for (u32 p = b->parent; p; p = ek_ui_at(ui, p)->parent) {
      if (ek_ui_at(ui, p)->desc.flags & EK_UI_POP_IN) {
        ek_ui_fx_enter(ui, ek_ui_at(ui, p));
        break;
      }
    }
    ek_ui_emit(ui, floats[a], clip, in_clickable, group);
  }
  ek_temp_end(scratch);
  ui->hit_cur = next;
  ek_ui_nav_scroll(ui);
  ek_ui_dock_frame_end(ui);
  ek_ui_tabs_frame_end(ui);
  // Popups keep their rects (presses outside them close them), and those not
  // built this frame close (unless opened this frame, after their begin).
  for (u32 i = 0; i < ui->popup_count; i++) {
    u32 b = ek_ui_find(ui, ui->popups[i].key);
    if (b && ui->boxes[b].last_frame == ui->frame_index) ui->popups[i].rect = ui->boxes[b].rect;
  }
  for (u32 i = 0; i < ui->popup_count; i++) {
    ek_ui_popup_state_t *p = &ui->popups[i];
    if (p->built != ui->frame_index && p->opened != ui->frame_index) {
      ek_ui_popup_close_from(ui, i);
      break;
    }
  }
  // The held box lets go on release, or when it is gone; focus goes with its box.
  if (ui->in.mouse_released[0] || (ui->active.v && !ek_ui_find(ui, ui->active))) ui->active = (ek_ui_key_t){0};
  if (ui->in.mouse_released[0] || !ui->in.mouse_down[0]) {
    ui->drag_window = (ek_ui_key_t){0};
    ui->drag_docked = false;
  }
  if (ui->focus.v) {
    u32 f = ek_ui_find(ui, ui->focus);
    if (!f || ui->boxes[f].last_frame != ui->frame_index) ui->focus = (ek_ui_key_t){0};
  }
}

u32 ek_ui_draw_items(ek_ui_t *ui, const ek_ui_draw_item_t **items) {
  *items = ui->items;
  return ui->item_count;
}

bool ek_ui_wants_mouse(ek_ui_t *ui) {
  return ui && (ui->hover_ui || ui->active.v || ui->drag_window.v);
}

bool ek_ui_wants_keyboard(ek_ui_t *ui) {
  return ui && (ui->focus.v || ui->nav_visible || ui->popup_count);
}

bool ek_ui_wants_gamepad(ek_ui_t *ui) {
  return ui && ui->nav_gamepad_on && (ui->nav_visible || ui->popup_count);
}

void ek_ui_set_clipboard_in(ek_ui_t *ui, sp_str_t text) {
  ui->clip_in = (sp_str_t){ ek_arena_cstr(ui->frame, text), text.len };
}

sp_str_t ek_ui_clipboard_out(ek_ui_t *ui) {
  return ui->clip_out;
}

bool ek_ui_ime_rect(ek_ui_t *ui, ek_rect_t *out) {
  if (ui->ime_valid) *out = ui->ime_rect;
  return ui->ime_valid;
}

ek_cursor_t ek_ui_cursor(ek_ui_t *ui) {
  if (ui->drag_window.v) return EK_CURSOR_RESIZE_ALL;
  return ui->hot_cursor;
}

// ---------------------------------------------------------------------------
// Themes: raddebugger's default palettes.

ek_ui_theme_t ek_ui_theme_dark(void) {
  return (ek_ui_theme_t){
    .font_size = 14.0f,
    .background = EK_COLOR(0x1f, 0x1f, 0x1f, 255),
    .background_alt = EK_COLOR(0x26, 0x26, 0x26, 255),
    .background_pop = EK_COLOR(0x33, 0x33, 0x33, 255),
    .field = EK_COLOR(0x17, 0x17, 0x17, 255),
    .button = EK_COLOR(0x2b, 0x2b, 0x2b, 255),
    .border = EK_COLOR(0x40, 0x40, 0x40, 255),
    .text = EK_COLOR(0xe5, 0xe5, 0xe5, 255),
    .text_weak = EK_COLOR(0xa4, 0xa4, 0xa4, 255),
    .text_good = EK_COLOR(0x32, 0xa8, 0x52, 255),
    .text_bad = EK_COLOR(0xcf, 0x52, 0x42, 255),
    .text_link = EK_COLOR(0x3a, 0x90, 0xbb, 255),
    .text_warn = EK_COLOR(0xd9, 0x9a, 0x2b, 255),
    .accent = EK_COLOR(0x23, 0x92, 0xeb, 255),
    .accent_text = EK_COLOR(255, 255, 255, 255),
    .hover = EK_COLOR(255, 255, 255, 255),
    .focus_border = EK_COLOR(0x23, 0x92, 0xeb, 255),
    .focus_overlay = EK_COLOR(0x22, 0x92, 0xeb, 0x14),
    .selection = EK_COLOR(0x99, 0xcc, 0xff, 0x40), // raddebugger: 0x0f, too faint on our darker fields
    .cursor = EK_COLOR(0x8a, 0xff, 0x00, 255),
    .shadow = EK_COLOR(0, 0, 0, 0x7f),
    .floating_background = EK_COLOR(0x1b, 0x1b, 0x1b, 0xc0), // over a blur (raddebugger's 0xaf, a little more solid)
    .blur = 10.0f,
    .floating_border = EK_COLOR(0xbf, 0xbf, 0xbf, 0x1f),
    .tab = EK_COLOR(0x33, 0x33, 0x33, 255),
    .tab_border = EK_COLOR(0x23, 0x92, 0xeb, 255),
    .tab_inactive = EK_COLOR(0, 0, 0, 0),
    .tab_inactive_border = EK_COLOR(0x42, 0x49, 0x4e, 255),
    .drop_site = EK_COLOR(255, 255, 255, 0x05),
    .drop_site_border = EK_COLOR(255, 255, 255, 0x0f),
    .inactive_panel = EK_COLOR(0, 0, 0, 0x16),
    .scrollbar = EK_COLOR(0x2b, 0x2b, 0x2b, 255),
    .scroll_thumb = EK_COLOR(0x4a, 0x4a, 0x4a, 255),
    .modal_shade = EK_COLOR(0, 0, 0, 0x80),
    .radius = 4.0f,
    .window_radius = 6.0f,
    .padding = 8.0f,
    .gap = 6.0f,
    .border_width = 1.0f,
    .shadow_size = 8.0f,
    .scrollbar_width = 10.0f,
    .animation = 60.0f,
  };
}

ek_ui_theme_t ek_ui_theme_light(void) {
  ek_ui_theme_t t = ek_ui_theme_dark();
  t.background = EK_COLOR(0xf4, 0xf4, 0xf4, 255);
  t.background_alt = EK_COLOR(0xe7, 0xe7, 0xe7, 255);
  t.background_pop = EK_COLOR(0xcb, 0xd8, 0xde, 255);
  t.field = EK_COLOR(255, 255, 255, 255);
  t.button = EK_COLOR(0xea, 0xea, 0xea, 255);
  t.border = EK_COLOR(0xb9, 0xb9, 0xb9, 255);
  t.text = EK_COLOR(0x10, 0x10, 0x10, 255);
  t.text_weak = EK_COLOR(0x4d, 0x4d, 0x4d, 255);
  t.hover = EK_COLOR(0, 0, 0, 255);
  t.focus_overlay = EK_COLOR(0x21, 0x92, 0xeb, 0x30);
  t.selection = EK_COLOR(0x21, 0x70, 0xbe, 0x51);
  t.cursor = EK_COLOR(0, 0, 0, 255);
  t.shadow = EK_COLOR(0x18, 0x3d, 0x8a, 0x40);
  t.floating_background = EK_COLOR(0xfa, 0xfa, 0xfa, 0xd0);
  t.floating_border = EK_COLOR(0, 0, 0, 0x30);
  t.scrollbar = EK_COLOR(0xe0, 0xe0, 0xe0, 255);
  t.scroll_thumb = EK_COLOR(0xb0, 0xb0, 0xb0, 255);
  t.modal_shade = EK_COLOR(0x20, 0x20, 0x30, 0x60);
  t.tab = EK_COLOR(255, 255, 255, 255);
  t.tab_inactive_border = EK_COLOR(0xc4, 0xc8, 0xcc, 255);
  t.drop_site = EK_COLOR(0, 0, 0, 0x08);
  t.drop_site_border = EK_COLOR(0, 0, 0, 0x20);
  t.inactive_panel = EK_COLOR(0, 0, 0, 0x08);
  return t;
}
