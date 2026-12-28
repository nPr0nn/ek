// The UI core (ek_ui.h): keys and the box cache, the frame's tree, scopes,
// signals, animation, navigation, popups' state; layout and the draw and hit
// lists are ek_ui_layout.c's. Pure: no ek_t, text is measured through the
// host. Unity fragment.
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
#define EK_UI_HIT_SCROLL_X (1u << 30)
#define EK_UI_HIT_SCROLL_Y (1u << 31)

// What the layout reads of a box, and its results before they are rounded (ek_ui_layout.c).
typedef struct {
  u32 first, last, next; // its flow children (0: none; the root is nobody's child)
  u32 parent;
  f32 size[2], pref[2], min[2], at[2];
  f32 value[2], lo[2], hi[2]; // the sizes asked for
  f32 pad[2], pad0[2];        // padding: both sides', the first side's
  f32 gap, text_h;
  u8 kind[2], along, bits;
  u16 count, growers; // flow children; those that grow along
  u8 align[2];
} ek_ui_node_t;

struct ek_ui_box {
  // What the layout and the draw list read and write of every box comes first, in two cache lines, and then the
  // description's layout half (a box is ~460 bytes).
  u32 parent, first, last, next; // this frame's tree
  u32 order;       // its place in the frame's building: its node is order + 1 (the root's is 0)
  s32 z;           // floating: its z plus its floating ancestors'
  u32 theme;       // the theme scope it was built under
  f32 wrap;        // text: the width it wrapped at; 0: one line
  u64 text_hash;   // its text's, for the measure cache (hashed once, at build)
  ek_vec2_t text_line; // its size on one line
  f32 text_h;      // its height, wrapped
  ek_rect_t rect;  // kept: the last layout, pixels
  ek_vec2_t scroll, scroll_target, content; // kept: its children's offset (scrolling boxes)
  ek_ui_key_t key;
  u64 last_frame;  // the frame it was last built in
  f32 hot, active, focus, open_t; // kept; open_t: EK_UI_POP_IN, 0..1 since it appeared
  sp_str_t text;
  bool is_text;
  bool text_breaks; // has a space to wrap at
  bool used;
  bool warned;     // a duplicate key was reported
  u32 hash_next;
  ek_ui_text_style_t text_style; // resolved at begin (pixels)
  ek_ui_box_desc_t desc; // lengths in pixels
  // Kept across frames (keyed boxes).
  u64 frames;      // consecutive frames built
  f32 anim;
  f32 lift_t;      // a window being dragged: lifted (fainter, a little smaller)
  f32 bar_t, bar_idle; // scrolling boxes: the scrollbar's visibility, seconds without activity
  f32 fade_t[2];   // scrolling boxes: the shade at the start and end edges (more content that way)
  f32 anim_at[2];  // EK_UI_ANIMATE_X/Y: where it is drawn on the way to its place
  ek_vec2_t pos, size; // windows: where the user put them and how big (logical pixels)
  bool placed, sized, open, open_set;
  s32 raise;       // windows: brought to the front
  u64 value;       // widgets' own (a tab bar's selected tab)
  f32 fvalue;      // (a colour picker's hue, a drag's remainder)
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
  ek_ui_key_t list;  // the box that scrolls it up and down; 0: none
  bool unseen;       // scrolled out of that one's sight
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
  f32 rate_fast; // menus opening, tabs growing, the dock preview (70, to the hover's 60)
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
  u32 *floats; // the floating ones' nodes
  u32 float_count;
  ek_ui_node_t *nodes; // and their layout, in the same order
  u32 built_count;
  u32 *built_before; // last frame's
  u32 built_before_count;
  u32 last_box;
  // Interaction.
  ek_ui_key_t hot, active, focus; // focus: the text field being edited
  ek_cursor_t hot_cursor;
  ek_ui_key_t last_click;
  f64 last_click_time;
  ek_vec2_t press_pos;
  bool hover_ui;
  bool animating;
  ek_ui_hit_t *hits[2];
  u32 hit_count[2];
  u32 hit_cur;
  s32 top_raise;
  // Navigation.
  ek_ui_key_t nav;          // the navigation focus
  bool by_pad;              // the last input was a gamepad's: text is written with the on-screen keyboard
  bool nav_visible;         // its ring shows (keys or a pad were used since the mouse)
  bool nav_activate;        // pressed from the keyboard or a pad this frame
  bool nav_moved;           // it moved this frame: scroll it into view
  bool nav_gamepad_on;
  bool nav_keyboard_off; // ek_ui_set_keyboard_nav(false)
  bool nav_keys_on;         // the keyboard is the UI's alone
  bool nav_enter;           // ek_ui_nav_enter was asked for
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
  bool drag_docked;         // dragging a docked tab: it stays until the drop
  u64 dock_focus;           // a window in the focused panel (its tab or a press inside it)
  u64 ghost_frame;          // the dragged tab's tag is built once a frame
  u64 preview_window;       // the dragged tab's window, shown live in its tag (this frame; 0: none)
  u32 preview_box;          // the tag's box it is drawn into
  s32 drop_tab_leaf;        // the leaf whose bar shows the placeholder (-1: none)
  u64 tab_menu_window;      // the window whose tab menu is open
  u64 tab_menu_space;       // and the dockspace it was opened in (which builds the menu)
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
  bool edit_next; // ek_ui_edit_next was asked for
  f32 blink;
  ek_vec2_t caret_anim;     // where the caret's trail starts (text pixels), easing to the caret
  u64 caret_anim_key;       // the field it belongs to
  f32 caret_x_goal;          // up and down keep the column; < 0: take it from the caret
  ek_ui_key_t drag_edit;     // the drag being typed into (double click): its text field's key
  u64 drag_edit_frame;       // the last frame it was built (a drag gone from the UI drops its edit)
  bool drag_edit_start;      // the field opens this frame: select all
  c8 drag_text[48];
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
static ek_ui_key_t ek_ui_keyboard_key(const char *name);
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
  ui->built_before = EK_PUSH_ARRAY(arena, u32, EK_UI_MAX_BOXES);
  ui->floats = EK_PUSH_ARRAY(arena, u32, EK_UI_MAX_BOXES);
  ui->nodes = EK_PUSH_ARRAY(arena, ek_ui_node_t, EK_UI_MAX_BOXES);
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

void ek_ui_set_keyboard_nav(ek_ui_t *ui, bool on) {
  ui->nav_keyboard_off = !on;
}

void ek_ui_set_keyboard_exclusive(ek_ui_t *ui, bool on) {
  ui->nav_keys_on = on;
}

void ek_ui_nav_enter(ek_ui_t *ui) {
  ui->nav_enter = true;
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

void ek_ui_clear_base_skin(ek_ui_t *ui) {
  if (!ui) return;
  ui->base.skin = NULL;
  ui->base.skin_user = NULL;
  if (ui->themes) {
    ui->themes[0].skin = NULL;
    ui->themes[0].skin_user = NULL;
  }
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

// What a key hashes: all of it, or from "###" on (the shown part before it can change: a window whose title is
// a file's name).
static sp_str_t ek_ui_key_part(sp_str_t s) {
  for (u32 i = 0; i + 2u < s.len; i++) {
    if (s.data[i] == '#' && s.data[i + 1u] == '#' && s.data[i + 2u] == '#') return (sp_str_t){ s.data + i, s.len - i };
  }
  return s;
}

ek_ui_key_t ek_ui_key(ek_ui_t *ui, sp_str_t key) {
  if (!key.len) return (ek_ui_key_t){0};
  ek_ui_key_t seed = ui->depth ? ui->seeds[ui->depth - 1u] : (ek_ui_key_t){0};
  return (ek_ui_key_t){ ek_ui_hash(seed.v, ek_ui_key_part(key)) };
}

// Keys that don't depend on where they are built (popups, windows).
static ek_ui_key_t ek_ui_key_global(sp_str_t key) {
  return key.len ? (ek_ui_key_t){ ek_ui_hash(0, ek_ui_key_part(key)) } : (ek_ui_key_t){0};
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
  b->key = (ek_ui_key_t){0}; // the rest is cleared when it is taken again
  b->used = false;
  b->hash_next = ui->free_head;
  ui->free_head = i;
}

static u32 ek_ui_alloc(ek_ui_t *ui, ek_ui_key_t key) {
  u32 i = ui->free_head;
  if (!i) return 0; // full: the sink
  ui->free_head = ui->boxes[i].hash_next;
  // All zero but the description: the caller writes all of it.
  ek_ui_box_t *b = &ui->boxes[i];
  const u64 at = offsetof(ek_ui_box_t, desc), after = at + sizeof(b->desc);
  EK_MEM_ZERO(b, at);
  EK_MEM_ZERO((u8 *)b + after, sizeof(*b) - after);
  b->key = key;
  b->used = true;
  if (key.v) {
    u32 *head = &ui->hash[key.v & (EK_UI_HASH_SLOTS - 1u)];
    b->hash_next = *head;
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
  // (Whatever is in use was built in the last frame or the one before it.)
  for (u32 n = 0; n < ui->built_before_count; n++) {
    if (n + 8u < ui->built_before_count) EK_PREFETCH((const c8 *)&ui->boxes[ui->built_before[n + 8u]] + 64);
    ek_ui_box_t *b = &ui->boxes[ui->built_before[n]];
    if (b->used && b->last_frame != ui->frame_index) ek_ui_free(ui, ui->built_before[n]);
  }
  for (u32 n = 0; n < ui->built_count; n++) {
    if (n + 8u < ui->built_count) EK_PREFETCH((const c8 *)&ui->boxes[ui->built[n + 8u]] + 64);
    ek_ui_box_t *b = &ui->boxes[ui->built[n]];
    if (b->used && !b->key.v) ek_ui_free(ui, ui->built[n]);
  }
  u32 *before = ui->built_before;
  ui->built_before = ui->built;
  ui->built_before_count = ui->built_count;
  ui->built = before;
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
  // value += (target - value) * (1 - 2^(-k dt)); k = 60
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
  f32 base_step = ui->themes[0].wheel_step > 0.0f ? ui->themes[0].wheel_step : 48.0f;
  f32 step = base_step * ui->in.scale;
  ui->animating = false;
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
    // release; focus is instant.
    b->hot += (hot - b->hot) * ui->rate;
    if (ek_absf(hot - b->hot) < 0.005f) b->hot = hot;
    else ui->animating = true;
    b->active = active > 0.0f ? 1.0f : b->active * (1.0f - ui->rate);
    if (b->active < 0.005f) b->active = 0.0f;
    else if (active == 0.0f) ui->animating = true;
    b->focus = focus;
    if (b->desc.flags & EK_UI_POP_IN) {
      b->open_t += (1.0f - b->open_t) * ui->rate_fast;
      if (b->open_t > 0.995f) b->open_t = 1.0f;
      else ui->animating = true;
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
  else ui->animating = true;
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
  // A drag's end is no click for double clicks: drag, then click soon after, isn't one.
  f32 moved = ek_absf(in->mouse.x - ui->press_pos.x) + ek_absf(in->mouse.y - ui->press_pos.y);
  if (s.released && s.hovered && moved > 4.0f * in->scale) ui->last_click = (ek_ui_key_t){0};
  else if (s.released && s.hovered) {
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
// list: only stops in it, those out of sight too; else only those in sight.
static s32 ek_ui_nav_pick(const ek_ui_nav_t *navs, u32 n, ek_ui_key_t group, ek_ui_key_t list, ek_rect_t from, f32 dx,
                          f32 dy, u64 skip) {
  f32 cx = from.x + from.width * 0.5f, cy = from.y + from.height * 0.5f;
  s32 best = -1;
  f32 best_score = 1e30f;
  for (u32 i = 0; i < n; i++) {
    const ek_ui_nav_t *v = &navs[i];
    if (v->key.v == skip || v->group.v != group.v) continue;
    if (list.v ? v->list.v != list.v : v->unseen) continue;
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

// Up and down don't pass a list by: from `from` to the stop `to`, the nearest one in a list that lies wholly between them and over
// or under `from`. A narrow stop at the side of its row would lose against a button far below, but in line; else `to` itself.
static s32 ek_ui_nav_enter_list(ek_ui_t *ui, const ek_ui_nav_t *navs, u32 n, ek_ui_key_t group, ek_rect_t from, f32 dy, s32 to) {
  if (to < 0 || navs[to].list.v) return to;
  ek_rect_t end = navs[to].rect;
  s32 best = -1;
  f32 best_gap = 1e30f;
  for (u32 i = 0; i < n; i++) {
    const ek_ui_nav_t *v = &navs[i];
    u32 list = v->group.v == group.v && !v->unseen ? ek_ui_find(ui, v->list) : 0u;
    if (!list) continue;
    ek_rect_t l = ui->boxes[list].rect, r = v->rect;
    if (l.x >= from.x + from.width || l.x + l.width <= from.x) continue;
    f32 gap = dy > 0.0f ? r.y - (from.y + from.height) : from.y - (r.y + r.height);
    f32 left = dy > 0.0f ? end.y - (r.y + r.height) : r.y - (end.y + end.height);
    if (gap < 0.0f || left < 0.0f || gap >= best_gap) continue; // of one row, the first
    best_gap = gap;
    best = (s32)i;
  }
  return best >= 0 ? best : to;
}

static void ek_ui_nav_begin(ek_ui_t *ui) {
  u32 nav = ui->in.nav;
  if (ui->in.nav_gamepad) ui->by_pad = true;
  else if (nav || ui->in.keys || ui->in.text.len || ui->in.mouse_moved || ui->in.mouse_pressed[0]) ui->by_pad = false;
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
  // keyboard); a text area keeps it (it indents), unless the keyboard is the UI's alone.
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
    bool multi = f && (ui->boxes[f].desc.flags & EK_UI_MULTILINE);
    if (ui->in.nav_gamepad && (nav & EK_UI_NAV_ACTIVATE)) { // a pad comes to a field somebody else began
      ek_ui_keyboard_start(ui, ui->focus, true);
      return;
    }
    u32 leaves = EK_UI_NAV_NEXT | EK_UI_NAV_PREV | (ui->nav_keys_on && !multi ? EK_UI_NAV_UP | EK_UI_NAV_DOWN : 0u);
    if (!(nav & leaves) || !f || (multi && !ui->nav_keys_on)) return;
    nav &= leaves;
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
  ek_ui_key_t group = ui->osk_open ? ek_ui_keyboard_key("##panel") : ui->popup_count ? ui->popups[ui->popup_count - 1u].key : (cur >= 0 ? navs[cur].group : (ek_ui_key_t){0});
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
  if (nav & EK_UI_NAV_ACTIVATE) {
    ui->nav_activate = true;
    ui->in.keys &= ~(u32)EK_UI_KEY_ENTER; // a field that is written in from now on doesn't get this press, too
    ui->in.text = (sp_str_t){0};
  }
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
    ek_ui_key_t none = {0}, list = navs[cur].list;
    if (dy != 0.0f && list.v) next = ek_ui_nav_pick(navs, n, group, list, navs[cur].rect, 0.0f, dy, ui->nav.v); // to its end first
    if (dy != 0.0f && next < 0) {
      next = ek_ui_nav_pick(navs, n, group, none, navs[cur].rect, 0.0f, dy, ui->nav.v);
      if (!list.v) next = ek_ui_nav_enter_list(ui, navs, n, group, navs[cur].rect, dy, next);
    } else if (dx != 0.0f) next = ek_ui_nav_pick(navs, n, group, none, navs[cur].rect, dx, 0.0f, ui->nav.v);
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

// All is laid out: into the screen that has come.
static void ek_ui_nav_enters(ek_ui_t *ui) {
  const ek_ui_nav_t *navs = ui->navs[ui->hit_cur];
  u32 n = ui->nav_count[ui->hit_cur];
  if (!ui->nav_enter || !n) return;
  ui->nav_enter = false;
  if (ui->focus.v || ui->popup_count) return;
  bool there = false;
  for (u32 i = 0; i < n; i++) there = there || navs[i].key.v == ui->nav.v;
  if (!there) ek_ui_nav_set(ui, navs[0].key);
  ui->nav_visible = true;
}

void ek_ui_set_focus(ek_ui_t *ui, ek_ui_box_t *box) {
  if (!box || !box->key.v) return;
  ek_ui_nav_set(ui, box->key);
  ui->nav_visible = true;
  if (box->desc.flags & EK_UI_TEXT_INPUT) {
    ui->focus = box->key;
    ui->caret_reset = true;
  }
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

// Layout and the draw list are ek_ui_layout.c.

u32 ek_ui_draw_items(ek_ui_t *ui, const ek_ui_draw_item_t **items) {
  *items = ui->items;
  return ui->item_count;
}

u32 ek_ui_nav_input(ek_ui_t *ui) { return ui->focus.v ? 0u : ui->in.nav; }

bool ek_ui_wants_mouse(ek_ui_t *ui) {
  return ui && (ui->hover_ui || ui->active.v || ui->drag_window.v);
}

bool ek_ui_wants_keyboard(ek_ui_t *ui) {
  return ui && (ui->focus.v || ui->nav_visible || ui->popup_count);
}

bool ek_ui_popup_any(ek_ui_t *ui) { return ui && ui->popup_count; }

bool ek_ui_wants_text(ek_ui_t *ui) { return ui && ui->focus.v; }

bool ek_ui_wants_gamepad(ek_ui_t *ui) {
  return ui && ui->nav_gamepad_on && (ui->nav_visible || ui->popup_count);
}

bool ek_ui_animating(ek_ui_t *ui) {
  return ui && (ui->animating || ui->toast_count > 0);
}

void ek_ui_set_clipboard_in(ek_ui_t *ui, sp_str_t text) {
  ui->clip_in = (sp_str_t){ ek_arena_cstr(ui->frame, text), text.len };
}

void ek_ui_copy_text(ek_ui_t *ui, sp_str_t text) { ui->clip_out = (sp_str_t){ ek_arena_cstr(ui->frame, text), text.len }; }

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
// Themes: the default palettes.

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
    .selection = EK_COLOR(0x99, 0xcc, 0xff, 0x40), // 0x0f is too faint on our darker fields
    .cursor = EK_COLOR(0x8a, 0xff, 0x00, 255),
    .shadow = EK_COLOR(0, 0, 0, 0x7f),
    .floating_background = EK_COLOR(0x1b, 0x1b, 0x1b, 0xc0), // over a blur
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
