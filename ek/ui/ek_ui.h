#ifndef EK_UI_H
#define EK_UI_H

#include "ek.h"

// The UI: immediate-mode code, a retained cache.
// One framework for developer tools and for game UI.
//
// Every frame the program builds a tree of boxes (ek_ui_button(ui, "Play")
// makes a few). A box with a key (a hash of its string and its parent's key)
// finds last frame's box: hover and press animations, scroll offsets, focus,
// open popups and text fields carry over without the program storing
// anything. Boxes not built in a frame are gone after it. Interactions
// (signals) use last frame's layout and this frame's input, so a widget knows
// it was clicked the moment it is built.
//
// Layout, per axis: a box is FIT (its content), GROW
// (shares what its parent has left), FIXED (pixels) or PERCENT (of its
// parent), each with a min and max. Children go in a row or a column with a
// gap, inside padding, aligned; when they don't fit, the ones that may shrink
// do (text wraps at word breaks down to its longest word). Floating boxes
// leave the flow and attach a point of theirs to a point of their parent or
// the screen (tooltips, menus, windows), drawn above in z order. Boxes may
// clip and scroll their children.
//
// The look is the program's: a theme (colours, sizes, fonts; scoped with
// EK_UI_THEME), each box's own description, and a skin function that may draw
// any box itself, knowing what it is (its kind: a button, a tab, a window
// title...) and its state (hovered, pressed, focused, selected). The default
// look is flat, dense and subtle.
//
// Mouse, keyboard and gamepad all drive it: Tab and the arrows or the d-pad
// move a focus ring between widgets, Enter, Space or the pad's south button
// press them, Escape or east backs out.
//
// Units are logical pixels, multiplied by the UI's scale (the window's
// content scale unless set): crisp on every display. The engine's UI draws
// over everything at window pixels when ek_draw_end runs. Lane 0, between
// ek_draw_begin and ek_draw_end. Strings are copied: pass temporaries.
//
// The core (boxes, layout, signals, navigation, popups, docking) and the
// widgets are pure (ek_ui_core.c and friends): tests drive them with scripted
// input and their own text metrics, no window. ek_ui_engine.c connects them to ek.h.

typedef struct ek_ui ek_ui_t;
typedef struct ek_ui_box ek_ui_box_t;
typedef struct { u64 v; } ek_ui_key_t; // 0: none (the box keeps no state)

#define EK_UI_MAX_BOXES 16384u // boxes in a frame (and kept across frames)

typedef enum {
  EK_UI_ROW = 0,  // children left to right
  EK_UI_COLUMN,   // top to bottom
} ek_ui_direction_t;

typedef enum {
  EK_UI_SIZE_FIT = 0, // its content (and padding)
  EK_UI_SIZE_GROW,    // its content, then an even share of the parent's leftover space
  EK_UI_SIZE_FIXED,   // value pixels
  EK_UI_SIZE_PERCENT, // value (0..1) of the parent's content box
} ek_ui_size_kind_t;

typedef struct {
  ek_ui_size_kind_t kind;
  f32 value;
  f32 min, max; // pixels; max 0: no limit
} ek_ui_size_t;

#define EK_UI_FIT(...)    ((ek_ui_size_t){ .kind = EK_UI_SIZE_FIT, __VA_ARGS__ })     // EK_UI_FIT(.min = 80)
#define EK_UI_GROW(...)   ((ek_ui_size_t){ .kind = EK_UI_SIZE_GROW, __VA_ARGS__ })    // EK_UI_GROW(.max = 300)
#define EK_UI_FIXED(px)   ((ek_ui_size_t){ .kind = EK_UI_SIZE_FIXED, .value = (px) })
#define EK_UI_PERCENT(p)  ((ek_ui_size_t){ .kind = EK_UI_SIZE_PERCENT, .value = (p) })

typedef enum { EK_UI_ALIGN_START = 0, EK_UI_ALIGN_CENTER, EK_UI_ALIGN_END } ek_ui_align_t;

typedef struct {
  f32 left, right, top, bottom;
} ek_ui_pad_t;

#define EK_UI_PAD(p)       ((ek_ui_pad_t){ (p), (p), (p), (p) })
#define EK_UI_PAD_XY(x, y) ((ek_ui_pad_t){ (x), (x), (y), (y) })

// Floating: out of the parent's flow. The box's own point `self` lands on the
// target's point `to`, moved by offset.
typedef enum {
  EK_UI_FLOAT_NONE = 0,
  EK_UI_FLOAT_PARENT, // against the parent's box (a slider's knob, a field's caret)
  EK_UI_FLOAT_SCREEN, // against the whole UI (windows, popups, HUD corners)
} ek_ui_float_kind_t;

typedef enum {
  EK_UI_LEFT_TOP = 0, EK_UI_CENTER_TOP, EK_UI_RIGHT_TOP,
  EK_UI_LEFT_CENTER, EK_UI_CENTER, EK_UI_RIGHT_CENTER,
  EK_UI_LEFT_BOTTOM, EK_UI_CENTER_BOTTOM, EK_UI_RIGHT_BOTTOM,
} ek_ui_point_t;

typedef struct {
  ek_ui_float_kind_t kind;
  ek_ui_point_t self, to;
  ek_vec2_t offset;
  s32 z; // above the flow and lower z (adds to floating ancestors'); ties: build order
} ek_ui_float_t;

// What boxes do (flags).
enum {
  EK_UI_CLICKABLE = 1u << 0,      // hover, press, click, drag
  EK_UI_TEXT_INPUT = 1u << 1,     // takes the keyboard when clicked (text fields)
  EK_UI_OPAQUE = 1u << 2,         // takes the mouse from what's under it (set by a background)
  EK_UI_NO_WRAP = 1u << 3,        // text: one line, never wrapped
  EK_UI_DISABLED = 1u << 4,       // no signals; drawn dimmed
  EK_UI_NAV = 1u << 5,            // a stop for keyboard and gamepad navigation
  EK_UI_HOT_EFFECTS = 1u << 6,    // the theme's hover look (brighten, lift)
  EK_UI_ACTIVE_EFFECTS = 1u << 7, // the theme's pressed look (sunk in)
  EK_UI_SELECTED = 1u << 8,       // drawn selected (lists, tabs, menu bar items)
  EK_UI_NAV_GROUP = 1u << 9,      // navigation stays inside while the focus is (popups, modals)
  EK_UI_ANIMATE_X = 1u << 10,     // slides to a new x instead of jumping (tabs making room)
  EK_UI_ANIMATE_Y = 1u << 11,
  EK_UI_POP_IN = 1u << 12,        // opens growing from 90% and fading in, with its children (popups, menus, tooltips)
  EK_UI_ELLIPSIS = 1u << 13,      // text: one line that may shrink to nothing, cut with "…" when it doesn't fit
  EK_UI_NAV_KEEPS_X = 1u << 28,   // left and right adjust it (sliders): navigation doesn't leave sideways
};

// What a box is, for skins: a skin draws a TAB its own way and leaves the rest.
typedef enum {
  EK_UI_KIND_BOX = 0, EK_UI_KIND_LABEL, EK_UI_KIND_BUTTON, EK_UI_KIND_CHECKBOX, EK_UI_KIND_RADIO,
  EK_UI_KIND_TOGGLE, EK_UI_KIND_TOGGLE_KNOB, EK_UI_KIND_SLIDER, EK_UI_KIND_SLIDER_TRACK, EK_UI_KIND_SLIDER_FILL,
  EK_UI_KIND_SLIDER_KNOB, EK_UI_KIND_FIELD, EK_UI_KIND_CARET, EK_UI_KIND_SELECTION, EK_UI_KIND_PROGRESS,
  EK_UI_KIND_PROGRESS_FILL, EK_UI_KIND_SEPARATOR, EK_UI_KIND_WINDOW, EK_UI_KIND_TITLE, EK_UI_KIND_TAB_BAR,
  EK_UI_KIND_TAB, EK_UI_KIND_TAB_LINE, EK_UI_KIND_MENU_BAR, EK_UI_KIND_MENU_BUTTON, EK_UI_KIND_POPUP, EK_UI_KIND_MENU_ITEM,
  EK_UI_KIND_TOOLTIP, EK_UI_KIND_ROW, EK_UI_KIND_HEADER, EK_UI_KIND_SCROLLBAR, EK_UI_KIND_SCROLL_THUMB,
  EK_UI_KIND_SPLITTER, EK_UI_KIND_DROP_TARGET, EK_UI_KIND_DROPDOWN, EK_UI_KIND_IMAGE, EK_UI_KIND_ICON,
  EK_UI_KIND_SWATCH, EK_UI_KIND_GRIP, EK_UI_KIND_MODAL_SHADE, EK_UI_KIND_PANEL, EK_UI_KIND_DOCK, EK_UI_KIND_TABLE,
  EK_UI_KIND_KEYBOARD, EK_UI_KIND_KEY,
  EK_UI_KIND_CARD, EK_UI_KIND_BADGE, EK_UI_KIND_CHIP, EK_UI_KIND_AVATAR, EK_UI_KIND_SEGMENTED, EK_UI_KIND_SEGMENT,
  EK_UI_KIND_DAY, EK_UI_KIND_TOAST, EK_UI_KIND_ALERT, EK_UI_KIND_CHART,
  EK_UI_KIND_COUNT,
} ek_ui_kind_t;

// Small marks drawn in boxes with shapes (scale with the box: crisp at any
// size). Games bring their own as SVG images (ek_ui_box_desc_t.image) or an icon font.
typedef enum {
  EK_UI_ICON_NONE = 0,
  EK_UI_ICON_CHECK,      // a check mark, stroked up to icon_t
  EK_UI_ICON_DOT,        // a dot, icon_t of the box's size
  EK_UI_ICON_CHEVRON,    // pointing right, turned down by icon_t
  EK_UI_ICON_CLOSE,      // a cross
  EK_UI_ICON_PLUS, EK_UI_ICON_MINUS, EK_UI_ICON_MENU, EK_UI_ICON_SEARCH, EK_UI_ICON_FOLDER, EK_UI_ICON_FILE,
  EK_UI_ICON_PLAY, EK_UI_ICON_PAUSE, EK_UI_ICON_STOP, EK_UI_ICON_ARROW_UP, EK_UI_ICON_ARROW_DOWN,
  EK_UI_ICON_ARROW_LEFT, EK_UI_ICON_ARROW_RIGHT, EK_UI_ICON_GRIP, EK_UI_ICON_GEAR, EK_UI_ICON_STAR,
  EK_UI_ICON_HOME, EK_UI_ICON_EYE, EK_UI_ICON_CUBE, EK_UI_ICON_IMAGE, EK_UI_ICON_TEXT, EK_UI_ICON_CONSOLE,
  EK_UI_ICON_SQUARE, EK_UI_ICON_HEART, EK_UI_ICON_INFO, EK_UI_ICON_WARNING,
  EK_UI_ICON_INBOX, EK_UI_ICON_SEND, EK_UI_ICON_ARCHIVE, EK_UI_ICON_TRASH, EK_UI_ICON_BELL, EK_UI_ICON_SUN,
  EK_UI_ICON_MOON, EK_UI_ICON_USER, EK_UI_ICON_USERS, EK_UI_ICON_CALENDAR, EK_UI_ICON_CLOCK, EK_UI_ICON_CART,
  EK_UI_ICON_CHART, EK_UI_ICON_COPY, EK_UI_ICON_EDIT, EK_UI_ICON_DOWNLOAD, EK_UI_ICON_LOCK, EK_UI_ICON_LINK,
  EK_UI_ICON_FILTER, EK_UI_ICON_REFRESH, EK_UI_ICON_MAIL, EK_UI_ICON_TAG, EK_UI_ICON_TREND_UP,
  EK_UI_ICON_TREND_DOWN, EK_UI_ICON_REPLY, EK_UI_ICON_PACKAGE, EK_UI_ICON_GRID, EK_UI_ICON_CHECK_CIRCLE,
  EK_UI_ICON_COUNT,
} ek_ui_icon_t;

// A picture in a box: a texture (stretched over the box, rounded with it) or
// an SVG image (fitted, its aspect kept); times tint (all zero: white).
typedef struct {
  ek_texture_t texture;
  ek_rect_t src;    // texture pixels; zero: all of it
  ek_svg_t svg;
  ek_color_t tint;
} ek_ui_image_t;

// A box's look and layout. Zeroed fields are the defaults: a transparent row
// that fits its content, no padding, no gap, children at the start.
typedef struct ek_ui_draw_item ek_ui_draw_item_t;
typedef void ek_ui_draw_fn(ek_t *e, const ek_ui_draw_item_t *item, void *user);

typedef struct {
  // Layout (read by every layout pass: these come first, together in cache).
  ek_ui_size_t width, height;
  ek_ui_direction_t direction;
  ek_ui_pad_t padding;
  f32 gap;
  ek_ui_align_t align_x, align_y; // where the children sit
  u32 flags;                      // EK_UI_*
  bool clip;                      // children are cut to the box
  bool scroll_x, scroll_y;        // the wheel (shift: x) scrolls its overflow; implies clip
  ek_ui_float_t floating;
  u32 same_width;                 // text boxes with the same nonzero value are as wide as the widest (label columns)
  // Look.
  ek_color_t background;
  ek_color_t corners[4];          // a gradient instead: colours at the corners (top left, top right, bottom right, bottom left)
  ek_color_t border;
  f32 border_width;               // inside the box, like CSS
  f32 radius;
  f32 radii[4];                   // per corner (top left, top right, bottom right, bottom left), when any is set
  f32 shadow;                     // a soft drop shadow this many pixels wide
  f32 blur;                       // frosted glass: what's under it blurred this many pixels (floating panels: the theme's)
  ek_color_t shadow_color;        // alpha 0: the theme's
  ek_ui_icon_t icon;
  ek_color_t icon_color;
  f32 icon_t;                     // the icon's animation, 0..1
  ek_ui_image_t image;
  ek_ui_kind_t kind;
  ek_cursor_t cursor;             // the mouse's shape over it (EK_CURSOR_ARROW, the default, is 0)
  ek_ui_draw_fn *draw;            // drawn over the background, under the children (any lane); cut to the box with clip
  void *user;
} ek_ui_box_desc_t;

// Text in a box.
typedef struct {
  ek_font_t font;       // 0: the theme's
  f32 size;             // 0: the theme's
  ek_color_t color;     // all zero: the theme's
  ek_align_t align;     // within the box
} ek_ui_text_style_t;

// What happened to a box (from last frame's layout and this frame's input).
typedef struct {
  ek_ui_box_t *box;
  bool hovered;      // the mouse is over it, and nothing above it
  bool pressed;      // the left button went down on it this frame (or the nav focus was activated)
  bool down;         // it is being held (the press began on it)
  bool released;     // let go this frame after a press on it (inside or not)
  bool clicked;      // released over it, or activated from the keyboard or a gamepad
  bool double_clicked;
  bool right_clicked;
  bool focused;      // has the keyboard (text input) or the navigation focus
  bool changed;      // value widgets: the value changed this frame
  bool submitted;    // text fields: Enter ended the editing
  ek_vec2_t drag;    // mouse movement this frame while held (pixels)
  ek_vec2_t mouse;   // the mouse relative to the box's top left
} ek_ui_signal_t;

// The look. Lengths are logical pixels.
typedef bool ek_ui_skin_fn(ek_t *e, const ek_ui_draw_item_t *item, void *user);

typedef struct {
  ek_font_t font;           // 0: the built-in sans
  ek_font_t mono_font;      // 0: the built-in mono (text areas, code)
  ek_font_t bold_font;      // 0: the built-in bold (titles, metrics, ek_ui_label_pro's bold)
  f32 font_size;
  ek_color_t background;    // panels and windows
  ek_color_t background_alt;// title bars, tab bars, headers
  ek_color_t background_pop;// selected rows, active tabs
  ek_color_t field;         // text fields, tracks, wells
  ek_color_t button;
  ek_color_t border;
  ek_color_t text, text_weak, text_good, text_bad, text_link, text_warn;
  ek_color_t accent;        // checks, fills, the focused tab's line
  ek_color_t accent_text;   // text on the accent
  ek_color_t chosen_text;   // the label of what is chosen in a segmented control; all zero: text
  ek_color_t hover;         // the light that hot boxes take (alpha is scaled down)
  ek_color_t focus_border, focus_overlay;
  ek_color_t selection, cursor;
  ek_color_t shadow;
  ek_color_t floating_background, floating_border; // popups, menus, tooltips
  ek_color_t tab, tab_border;          // the selected tab: a rounded top with a border all around
  ek_color_t tab_inactive, tab_inactive_border;
  ek_color_t drop_site, drop_site_border; // docking: the drop squares and the preview of where a panel lands
  ek_color_t inactive_panel;           // over docked panels without the focus
  ek_color_t scrollbar, scroll_thumb;
  ek_color_t modal_shade;
  f32 radius;               // controls' corners
  f32 window_radius;        // windows and popups
  f32 padding;              // inside controls (x; y is 0.6 of it)
  f32 gap;                  // between widgets in a container
  f32 border_width;
  f32 row_height;           // controls' height; 0: from the font
  f32 shadow_size;          // windows and popups
  f32 blur;                 // floating panels blur what's under them this many pixels (10); 0: none
  f32 scrollbar_width;
  f32 wheel_step;           // logical pixels per mouse wheel notch; 0: 48
  f32 animation;            // k in 1 - 2^(-k dt): hover settles in 6.6 / k s (60: 110 ms); 0: instant
  f32 tooltip_delay;        // seconds over a widget before its tooltip opens (0)
  bool no_hot_effects, no_active_effects;
  // Draws any box itself (return true) or leaves it to the default look
  // (false). May run on any lane; ek_ui_draw_default draws a box the default way.
  ek_ui_skin_fn *skin;
  void *skin_user;
} ek_ui_theme_t;

ek_ui_theme_t ek_ui_theme_dark(void);  // the default
ek_ui_theme_t ek_ui_theme_light(void); // and light

// ---------------------------------------------------------------------------
// The engine's UI (ek_ui_engine.c): begun at the first ek_ui call in a frame,
// laid out and drawn at ek_draw_end, over the game, at window pixels.
ek_ui_t *ek_ui(ek_t *e);
// Scale: logical pixels to window pixels. 0 (the default): the window's content scale.
void     ek_ui_set_scale(ek_ui_t *ui, f32 scale);
f32      ek_ui_scale(ek_ui_t *ui); // this frame's: window pixels per logical pixel
// The UI has the mouse (it is over a box with a background or a control, or
// one is held), the keyboard (a text field has it, or navigation is on), or
// the gamepad (navigation is on): leave them to it.
bool     ek_ui_wants_mouse(ek_ui_t *ui);
bool     ek_ui_wants_keyboard(ek_ui_t *ui);
bool     ek_ui_wants_gamepad(ek_ui_t *ui);
// True while any box's scroll, hover, press, slide, pop-in or animate value is still moving (don't idle-sleep).
bool     ek_ui_animating(ek_ui_t *ui);
bool     ek_ui_wants_text(ek_ui_t *ui); // a text field is being edited (part of ek_ui_wants_keyboard)
// This frame's EK_UI_NAV_* bits, repeats included and none while text is edited: for screens that move the focus by a
// rule of their own (ek_ui_set_focus).
u32      ek_ui_nav_input(ek_ui_t *ui);
// Gamepad navigation (on by default): the d-pad and left stick move the
// focus, south presses, east backs out, the shoulders switch tabs.
void     ek_ui_set_gamepad_nav(ek_ui_t *ui, bool on);
// Keyboard navigation (on by default): Tab shows the focus ring, then the
// arrows move it and Enter or Space presses. Off, Tab and the arrows are the
// game's (popups still take the arrows while open).
void     ek_ui_set_keyboard_nav(ek_ui_t *ui, bool on);
// The keyboard is the UI's alone (off by default), for menus with no game under them: the arrows move the focus from the
// first press on, without Tab before them, Tab leaves text areas, and up and down leave one-line fields.
void     ek_ui_set_keyboard_exclusive(ek_ui_t *ui, bool on);
// Call it when a screen opens: once laid out, the focus is on its first stop, or where it was when the screen was last
// open. A field being edited keeps the focus.
void     ek_ui_nav_enter(ek_ui_t *ui);
// Escape (or the pad's east) closed something of the UI's this frame (a popup,
// the on-screen keyboard, a text field's editing): don't also take it as the game's "back".
bool     ek_ui_cancel_used(ek_ui_t *ui);
// The default look of one box (for skins that only add to it). Any lane.
void     ek_ui_draw_default(ek_t *e, const ek_ui_draw_item_t *item);

// ---------------------------------------------------------------------------
// Themes and scopes

void                 ek_ui_set_theme(ek_ui_t *ui, const ek_ui_theme_t *theme); // the base theme
void                 ek_ui_clear_base_skin(ek_ui_t *ui); // hot reload: clear persistent game skin pointer
const ek_ui_theme_t *ek_ui_theme(ek_ui_t *ui);                                 // the current one (scopes included)
void                 ek_ui_theme_push(ek_ui_t *ui, const ek_ui_theme_t *theme);
void                 ek_ui_theme_pop(ek_ui_t *ui);
#define EK_UI_THEME(ui, theme_ptr)                                                                           \
  for (int EK_SCOPE_VAR(ek_ui_once_) = (ek_ui_theme_push((ui), (theme_ptr)), 0); !EK_SCOPE_VAR(ek_ui_once_);  \
       EK_SCOPE_VAR(ek_ui_once_) = 1, ek_ui_theme_pop(ui))
// Building into a box made earlier this frame (a tab bar's content, a dock's panel).
void                 ek_ui_parent_push(ek_ui_t *ui, ek_ui_box_t *box);
void                 ek_ui_parent_pop(ek_ui_t *ui);
#define EK_UI_PARENT(ui, box)                                                                                \
  for (int EK_SCOPE_VAR(ek_ui_once_) = (ek_ui_parent_push((ui), (box)), 0); !EK_SCOPE_VAR(ek_ui_once_);       \
       EK_SCOPE_VAR(ek_ui_once_) = 1, ek_ui_parent_pop(ui))
// Widgets built inside are disabled (no signals, dimmed).
void                 ek_ui_disabled_push(ek_ui_t *ui, bool disabled);
void                 ek_ui_disabled_pop(ek_ui_t *ui);
#define EK_UI_DISABLED_IF(ui, cond)                                                                          \
  for (int EK_SCOPE_VAR(ek_ui_once_) = (ek_ui_disabled_push((ui), (cond)), 0); !EK_SCOPE_VAR(ek_ui_once_);    \
       EK_SCOPE_VAR(ek_ui_once_) = 1, ek_ui_disabled_pop(ui))

// ---------------------------------------------------------------------------
// Boxes. begin/end pairs nest; the scope macro does both.
ek_ui_box_t   *ek_ui_box_begin(ek_ui_t *ui, sp_str_t key, const ek_ui_box_desc_t *desc);
void           ek_ui_box_end(ek_ui_t *ui);
#define EK_UI_BOX(ui, key, ...)                                                                              \
  for (int EK_SCOPE_VAR(ek_ui_once_) = (ek_ui_box_begin((ui), sp_str_lit(key), &(ek_ui_box_desc_t){ __VA_ARGS__ }), 0); \
       !EK_SCOPE_VAR(ek_ui_once_); EK_SCOPE_VAR(ek_ui_once_) = 1, ek_ui_box_end(ui))
// Unkeyed layout helpers: a row or a column that fits its content, with the theme's gap.
#define EK_UI_ROW(ui, ...)    EK_UI_BOX((ui), "", .direction = EK_UI_ROW, .gap = ek_ui_theme(ui)->gap, .align_y = EK_UI_ALIGN_CENTER, __VA_ARGS__)
#define EK_UI_COLUMN(ui, ...) EK_UI_BOX((ui), "", .direction = EK_UI_COLUMN, .gap = ek_ui_theme(ui)->gap, __VA_ARGS__)

// A box of text (a leaf). key "": unkeyed. Text after "##" in a key isn't shown; with "###", only what follows is the
// key, so the shown part may change (a window titled "name.png###doc3").
ek_ui_box_t   *ek_ui_text_box(ek_ui_t *ui, sp_str_t key, sp_str_t text, const ek_ui_text_style_t *style,
                              const ek_ui_box_desc_t *desc);
ek_ui_signal_t ek_ui_signal(ek_ui_t *ui, ek_ui_box_t *box);
// The box's state, kept across frames while it is built every frame.
typedef struct {
  ek_ui_key_t key;
  ek_rect_t rect;         // last frame's, window pixels
  f32 hot, active, focus; // 0..1, animated toward hovered, held, focused
  ek_vec2_t scroll;       // its children's offset (scrolling boxes)
  ek_vec2_t content;      // its children's extent, padding included (last frame)
  u64 frames;             // consecutive frames it has been built
} ek_ui_box_state_t;
ek_ui_box_state_t ek_ui_box_state(ek_ui_box_t *box);
ek_ui_box_desc_t *ek_ui_box_desc(ek_ui_box_t *box); // change the look after begin (colours: lengths are pixels now)
ek_ui_key_t    ek_ui_key(ek_ui_t *ui, sp_str_t key); // the key a box made here with that string would get
// The box's own animated value, eased toward target each frame (0..1 toggles, openings).
ek_color_t     ek_ui_mix(ek_color_t a, ek_color_t b, f32 t); // a theme colour on the way to another
f32            ek_ui_animate(ek_ui_t *ui, ek_ui_box_t *box, f32 target);
// A scrolling box's offset, set (pixels; it eases there).
void           ek_ui_scroll_to(ek_ui_box_t *box, ek_vec2_t offset);
// The last box built (for tooltips and context menus on any widget).
ek_ui_box_t   *ek_ui_last(ek_ui_t *ui);

// ---------------------------------------------------------------------------
// Widgets. Labels are keys: "Play", or "Play##menu" to tell two apart.

void           ek_ui_label(ek_ui_t *ui, sp_str_t text);
void           ek_ui_labelf(ek_ui_t *ui, const char *fmt, ...);  // sp_fmt formats
void           ek_ui_text_weak(ek_ui_t *ui, sp_str_t text);      // secondary text, wraps
void           ek_ui_text_colored(ek_ui_t *ui, sp_str_t text, ek_color_t color);
void           ek_ui_heading(ek_ui_t *ui, sp_str_t text);        // larger, for sections
ek_ui_signal_t ek_ui_button(ek_ui_t *ui, sp_str_t label);
ek_ui_signal_t ek_ui_button_accent(ek_ui_t *ui, sp_str_t label); // the primary action
ek_ui_signal_t ek_ui_button_icon(ek_ui_t *ui, sp_str_t key, ek_ui_icon_t icon, sp_str_t label); // label "": icon only
ek_ui_signal_t ek_ui_checkbox(ek_ui_t *ui, sp_str_t label, bool *value);
ek_ui_signal_t ek_ui_toggle(ek_ui_t *ui, sp_str_t label, bool *value);   // a switch
ek_ui_signal_t ek_ui_radio(ek_ui_t *ui, sp_str_t label, u32 *value, u32 option);
ek_ui_signal_t ek_ui_slider(ek_ui_t *ui, sp_str_t label, f32 *value, f32 min, f32 max);
// A slider whose value reads as text writes it ("17:14") into out, returning what it wrote; about five letters fit.
typedef sp_str_t ek_ui_value_text_fn(f32 value, c8 *out, u32 size);
ek_ui_signal_t ek_ui_slider_pro(ek_ui_t *ui, sp_str_t label, f32 *value, f32 min, f32 max, ek_ui_value_text_fn *says);
// A slider's input on a box you draw yourself (EK_UI_CLICKABLE, EK_UI_NAV, EK_UI_NAV_KEEPS_X): min at its left edge, max
// at its right one; keys go by step. Returns the box's signal, `changed` included.
ek_ui_signal_t ek_ui_slider_box(ek_ui_t *ui, ek_ui_box_t *area, f32 *value, f32 min, f32 max, f32 step);
// A number dragged sideways (speed per pixel; min == max: no limits), shift slower; a double click types it
// (Enter or a click away applies, Escape keeps the old value).
ek_ui_signal_t ek_ui_drag_f32(ek_ui_t *ui, sp_str_t label, f32 *value, f32 speed, f32 min, f32 max);
ek_ui_signal_t ek_ui_drag_s32(ek_ui_t *ui, sp_str_t label, s32 *value, f32 speed, s32 min, s32 max);
// One line of editable text in buf (UTF-8, null-terminated, cap bytes with the null).
ek_ui_signal_t ek_ui_text_field(ek_ui_t *ui, sp_str_t label, c8 *buf, u32 cap);
// Lines of text that wrap, height logical pixels tall (0: grows with the text).
ek_ui_signal_t ek_ui_text_area(ek_ui_t *ui, sp_str_t label, c8 *buf, u32 cap, f32 height);
void           ek_ui_edit_next(ek_ui_t *ui); // the next field or area starts being edited: for a window that opens on it
void           ek_ui_progress(ek_ui_t *ui, f32 fraction);
void           ek_ui_separator(ek_ui_t *ui);
void           ek_ui_spacer(ek_ui_t *ui); // takes the leftover space in its row or column
void           ek_ui_space(ek_ui_t *ui, f32 pixels);
// A tooltip near the mouse while over is hovered (after a moment).
void           ek_ui_tooltip(ek_ui_t *ui, ek_ui_signal_t over, sp_str_t text);
// Collapsible section: true while open.
bool           ek_ui_collapsing(ek_ui_t *ui, sp_str_t label, bool open_by_default);
// A tree node: an indented, collapsible row; its children go between it and
// ek_ui_tree_pop when it returns true. leaf: no arrow, never opens.
typedef struct {
  ek_ui_icon_t icon;
  bool open_by_default;
  bool leaf;
  bool selected;
} ek_ui_tree_t;
bool           ek_ui_tree_node(ek_ui_t *ui, sp_str_t label, const ek_ui_tree_t *opts);
ek_ui_signal_t ek_ui_tree_signal(ek_ui_t *ui); // the last tree node's row
void           ek_ui_tree_pop(ek_ui_t *ui);
// A row that can be selected (lists): full width, highlighted when selected.
ek_ui_signal_t ek_ui_selectable(ek_ui_t *ui, sp_str_t label, bool selected);
ek_ui_signal_t ek_ui_selectable_icon(ek_ui_t *ui, sp_str_t label, ek_ui_icon_t icon, bool selected);
// A list: a scrolling column, height logical pixels (0: grows), with a scrollbar.
ek_ui_box_t   *ek_ui_list_begin(ek_ui_t *ui, sp_str_t key, f32 height);
void           ek_ui_list_end(ek_ui_t *ui);
// Scrolling regions with scrollbars (lists and windows use them).
ek_ui_box_t   *ek_ui_scroll_begin(ek_ui_t *ui, sp_str_t key, const ek_ui_box_desc_t *desc);
void           ek_ui_scroll_end(ek_ui_t *ui);
// Pictures: a texture or an SVG image at a size (logical pixels).
ek_ui_signal_t ek_ui_image(ek_ui_t *ui, sp_str_t key, ek_ui_image_t image, ek_vec2_t size, f32 radius);
ek_ui_signal_t ek_ui_icon(ek_ui_t *ui, ek_ui_icon_t icon, f32 size, ek_color_t color);
// A colour: a swatch that opens a picker (saturation and value, hue, alpha, hex).
ek_ui_signal_t ek_ui_color(ek_ui_t *ui, sp_str_t label, ek_color_t *color);
// A dropdown: one of items. Returns changed when the choice changes.
ek_ui_signal_t ek_ui_dropdown(ek_ui_t *ui, sp_str_t label, const char *const *items, u32 count, u32 *selected);

// ---------------------------------------------------------------------------
// Controls for apps (ek_ui_controls.c): what dashboards, inboxes and settings
// screens are made of, beside the tool widgets above.

// A tone colours a badge, an alert, a toast, an avatar or a delta (from the theme).
typedef enum {
  EK_UI_TONE_NEUTRAL = 0, EK_UI_TONE_ACCENT, EK_UI_TONE_INFO, EK_UI_TONE_GOOD, EK_UI_TONE_WARN, EK_UI_TONE_BAD,
  EK_UI_TONE_VIOLET,
} ek_ui_tone_t;
ek_color_t ek_ui_tone_color(ek_ui_t *ui, ek_ui_tone_t tone);

// Text with a size (a multiple of the theme's), weight and colour.
typedef struct {
  f32 scale;            // of the theme's font size; 0: 1
  bool bold;            // the theme's bold font
  bool weak;            // text_weak
  ek_ui_tone_t tone;    // a tone's colour (NEUTRAL: text, or text_weak when weak)
  ek_color_t color;     // all zero: from tone and weak
  ek_align_t align;
  bool ellipsis;        // one line, cut with "…" when it doesn't fit (EK_UI_ELLIPSIS)
  bool no_wrap;
  ek_ui_size_t width;   // the box's (FIT by default; GROW to align in a row)
} ek_ui_label_t;
ek_ui_box_t   *ek_ui_label_pro(ek_ui_t *ui, sp_str_t text, const ek_ui_label_t *opts);
void           ek_ui_title(ek_ui_t *ui, sp_str_t text);  // a page's title: large and bold

// Cards: a rounded panel with a border, a column inside; an optional title
// (bold) and subtitle (weak) on top.
typedef struct {
  ek_ui_size_t width, height; // zero: GROW and FIT
  const char *title, *subtitle;
  f32 padding;                // 0: twice the theme's
  f32 gap;                    // 0: twice the theme's
  bool row;                   // children side by side (under the title); else a column
} ek_ui_card_t;
ek_ui_box_t *ek_ui_card_begin(ek_ui_t *ui, sp_str_t key, const ek_ui_card_t *opts);
void         ek_ui_card_end(ek_ui_t *ui);
#define EK_UI_CARD(ui, key, ...)                                                                             \
  for (int EK_SCOPE_VAR(ek_ui_once_) = (ek_ui_card_begin((ui), sp_str_lit(key), &(ek_ui_card_t){ __VA_ARGS__ }), 0); \
       !EK_SCOPE_VAR(ek_ui_once_); EK_SCOPE_VAR(ek_ui_once_) = 1, ek_ui_card_end(ui))

// A number with its name and change: "Revenue", "$64,210", "+12.4%" (a
// delta starting with '-' trends down; the tone colours it).
void           ek_ui_metric(ek_ui_t *ui, sp_str_t label, sp_str_t value, sp_str_t delta, ek_ui_tone_t tone);
// A small tinted label ("Paid", "Work"); _pro adds a dot or an icon before it.
typedef struct { ek_ui_tone_t tone; bool dot; ek_ui_icon_t icon; } ek_ui_badge_t;
void           ek_ui_badge(ek_ui_t *ui, sp_str_t text, ek_ui_tone_t tone);
void           ek_ui_badge_pro(ek_ui_t *ui, sp_str_t text, const ek_ui_badge_t *opts);
// A pill that toggles (filters, a build matrix), with a check while on.
ek_ui_signal_t ek_ui_chip(ek_ui_t *ui, sp_str_t label, bool *on);
// A person: initials in a circle coloured from the name, size logical pixels
// (0: two rows), and a status dot of a tone (NEUTRAL: none).
void           ek_ui_avatar(ek_ui_t *ui, sp_str_t name, f32 size, ek_ui_tone_t status);
// One of a few choices side by side; the selection slides between them.
typedef struct {
  bool fill;                  // as wide as its parent, the choices sharing it
  const ek_ui_icon_t *icons;  // one per item, or NULL
  f32 icon_size;              // 0: the text size
  bool focus;                 // move the focus to the chosen one: the game changed it itself (a shoulder button, Page Down)
} ek_ui_segmented_t;
// *selected past the last one: none is chosen.
ek_ui_signal_t ek_ui_segmented(ek_ui_t *ui, sp_str_t key, const char *const *items, u32 count, u32 *selected);
ek_ui_signal_t ek_ui_segmented_pro(ek_ui_t *ui, sp_str_t key, const char *const *items, u32 count, u32 *selected,
                                   const ek_ui_segmented_t *opts);
// A sidebar's entry: icon, label, and a count or note on the right ("12"; "" none).
ek_ui_signal_t ek_ui_nav_item(ek_ui_t *ui, sp_str_t label, ek_ui_icon_t icon, sp_str_t note, bool selected);
// An integer with - and + buttons (and the arrows, and the pad).
ek_ui_signal_t ek_ui_stepper(ek_ui_t *ui, sp_str_t label, s32 *value, s32 min, s32 max);
// Stars: 0..max, hover shows what a click would set; clicking the current value clears it.
ek_ui_signal_t ek_ui_rating(ek_ui_t *ui, sp_str_t key, u32 *value, u32 max);
// A message in a tinted box: an icon for its tone, a bold title, text that wraps.
void           ek_ui_alert(ek_ui_t *ui, ek_ui_tone_t tone, sp_str_t title, sp_str_t text);
// A month to pick a day from: arrows change the month, outside days are
// dimmed, today has a ring. True when a day is picked (date changes). today:
// the game's (ek_date_now is the machine's: replays see another day).
bool           ek_ui_calendar(ek_ui_t *ui, sp_str_t key, ek_date_t *date, ek_date_t today);
// Toasts: short messages in the bottom right corner that leave after a few
// seconds of game time (not while hovered); a click dismisses one.
void           ek_ui_toast(ek_ui_t *ui, sp_str_t text, ek_ui_tone_t tone);
// A command palette: a modal with a field that filters the items as you type
// (letters in order, best matches first); arrows pick, Enter or a click
// chooses. Open it (Ctrl+K is the program's to bind), then build it every
// frame: it returns the chosen item's index once, else -1.
typedef struct {
  const char *name;
  const char *hint;     // on the right: a shortcut or a section ("Ctrl+N", "Page")
  ek_ui_icon_t icon;
} ek_ui_command_t;
void ek_ui_palette_open(ek_ui_t *ui, sp_str_t key);
s32  ek_ui_palette(ek_ui_t *ui, sp_str_t key, const ek_ui_command_t *items, u32 count);

// Charts (ek_ui_charts.c, the engine's: they draw with shapes). Series share
// the x axis: count values each, labels under it. Colours all zero: the
// palette's (ek_ui_chart_color). Hovering shows the values at the mouse.
typedef struct {
  const char *name;
  const f32 *values;
  ek_color_t color;
} ek_ui_series_t;
typedef struct {
  f32 height;                 // logical pixels; 0: 220
  const char *const *labels;  // count of them under the x axis, or NULL
  u32 count;                  // values per series
  f32 y_min, y_max;           // both 0: from the data (from 0, up to a round number)
  const char *prefix, *suffix;// around the y axis's numbers ("$", "k")
  bool area;                  // line charts: fill under the first series
  bool smooth;                // line charts: curves through the points
  bool no_legend;
} ek_ui_chart_t;
ek_color_t ek_ui_chart_color(u32 index);
void ek_ui_line_chart(ek_ui_t *ui, sp_str_t key, const ek_ui_series_t *series, u32 series_count, const ek_ui_chart_t *opts);
void ek_ui_bar_chart(ek_ui_t *ui, sp_str_t key, const ek_ui_series_t *series, u32 series_count, const ek_ui_chart_t *opts);
// A small line without axes (in a metric's card), size logical pixels.
void ek_ui_sparkline(ek_ui_t *ui, const f32 *values, u32 count, ek_vec2_t size, ek_color_t color);
// Shares of a whole as a ring; center text inside (the largest share's, or yours).
void ek_ui_donut(ek_ui_t *ui, sp_str_t key, const f32 *values, const ek_color_t *colors, u32 count, f32 size,
                 sp_str_t center, sp_str_t caption);
// A fraction as a ring with text in the middle ("76%"; "" none).
void ek_ui_progress_ring(ek_ui_t *ui, f32 fraction, f32 size, sp_str_t text);
// Something is happening: a turning arc.
void ek_ui_spinner(ek_ui_t *ui, f32 size);

// Popups: floating boxes that stay open until a click outside, Escape (or the
// pad's east button) or ek_ui_popup_close; nested ones close with their
// parent. Keys are global: open in one place, begin in another.
typedef struct {
  ek_rect_t anchor;   // pixels: below it (above when there is no room); zero: at the mouse when opened
  bool right;         // beside the anchor (submenus)
  f32 width;          // logical pixels; 0: fits, at least the anchor's width when below one
  bool modal;         // shades the screen and takes all input
  bool centered;      // in the middle of the screen (modals)
} ek_ui_popup_t;
void ek_ui_popup_open(ek_ui_t *ui, sp_str_t key, const ek_ui_popup_t *at);
bool ek_ui_popup_is_open(ek_ui_t *ui, sp_str_t key);
bool ek_ui_popup_any(ek_ui_t *ui); // any popup is open
bool ek_ui_popup_begin(ek_ui_t *ui, sp_str_t key);
void ek_ui_popup_end(ek_ui_t *ui);
void ek_ui_popup_close(ek_ui_t *ui); // the innermost open popup (from inside it: itself)
// A context menu for a box: opens on a right click on it (or the pad's west
// button while it has the focus); true while open.
bool ek_ui_context_begin(ek_ui_t *ui, ek_ui_signal_t on);
void ek_ui_context_end(ek_ui_t *ui);
// A modal dialog centered on screen: true while open.
bool ek_ui_modal_begin(ek_ui_t *ui, sp_str_t title, f32 width);
void ek_ui_modal_end(ek_ui_t *ui);

// Menus: a bar of menus (or menus in any popup); items return true when chosen.
void ek_ui_menu_bar_begin(ek_ui_t *ui);
void ek_ui_menu_bar_end(ek_ui_t *ui);
bool ek_ui_menu_begin(ek_ui_t *ui, sp_str_t label); // in a bar: a button; in a menu: a submenu
void ek_ui_menu_end(ek_ui_t *ui);
typedef struct {
  ek_ui_icon_t icon;
  const char *shortcut; // shown on the right ("Ctrl+S"); doesn't bind it
  bool *checked;        // a check mark, toggled when chosen
  bool disabled;
} ek_ui_menu_item_t;
bool ek_ui_menu_item(ek_ui_t *ui, sp_str_t label, const ek_ui_menu_item_t *opts);
#define EK_UI_MENU_BAR(ui) for (int EK_SCOPE_VAR(ek_ui_once_) = (ek_ui_menu_bar_begin(ui), 0); !EK_SCOPE_VAR(ek_ui_once_); EK_SCOPE_VAR(ek_ui_once_) = 1, ek_ui_menu_bar_end(ui))

// Forms: the labels of the widgets inside (sliders, drags, dropdowns, text
// fields, rows) sit in one column as wide as the widest, controls after it.
// A row puts a label in the column and any widgets after it (a checkbox).
void ek_ui_form_begin(ek_ui_t *ui, sp_str_t key);
void ek_ui_form_end(ek_ui_t *ui);
void ek_ui_form_row_begin(ek_ui_t *ui, sp_str_t label);
void ek_ui_form_row_end(ek_ui_t *ui);
#define EK_UI_FORM(ui, key) for (int EK_SCOPE_VAR(ek_ui_once_) = (ek_ui_form_begin((ui), sp_str_lit(key)), 0); !EK_SCOPE_VAR(ek_ui_once_); EK_SCOPE_VAR(ek_ui_once_) = 1, ek_ui_form_end(ui))
#define EK_UI_FORM_ROW(ui, label) for (int EK_SCOPE_VAR(ek_ui_once_) = (ek_ui_form_row_begin((ui), sp_str_lit(label)), 0); !EK_SCOPE_VAR(ek_ui_once_); EK_SCOPE_VAR(ek_ui_once_) = 1, ek_ui_form_row_end(ui))

// A form for any struct described with EK_REFLECT (base/ek_reflect.h): sliders between limits, drags, checkboxes,
// dropdowns for enums, text fields, colours; structs and arrays inside fold. True when something changed value.
//   ek_ui_inspect(ui, sp_str_lit("player"), EK_TYPE(player_t), &player);
#define EK_UI_INSPECT_MOST 256u // of an array's elements shown
bool ek_ui_inspect(ek_ui_t *ui, sp_str_t key, const ek_type_t *type, void *value);

// Tabs: a bar, then the selected tab's content (tab returns true for it).
typedef struct {
  ek_ui_icon_t icon;
  ek_ui_image_t image; // an SVG or texture icon instead
  bool *open;          // a close button that sets it false
} ek_ui_tab_t;
void ek_ui_tab_bar_begin(ek_ui_t *ui, sp_str_t key);
bool ek_ui_tab(ek_ui_t *ui, sp_str_t label, const ek_ui_tab_t *opts);
void ek_ui_tab_end(ek_ui_t *ui); // after a tab's content (only when tab returned true)
void ek_ui_tab_bar_end(ek_ui_t *ui);

// A window: a floating panel with a title bar that drags it, kept where the
// user left it; resizable from its edges and corner, collapsible, closable,
// dockable into a dockspace by dragging its title onto one. Content goes
// between begin and end (a column); begin returns false while collapsed,
// closed, or a hidden tab of a dock (still call end).
typedef struct {
  ek_vec2_t pos;      // first placement, logical pixels from the UI's top left
  f32 width, height;  // first size; 0: fits its content
  bool resizable;
  bool no_title;
  bool no_scroll;     // content past its height is cut, not scrolled
  bool no_padding;    // content to its edges, without a gap between children (a canvas, a 3D view)
  bool *open;         // a close button that sets it false (and false: not drawn)
  ek_ui_icon_t icon;  // on its title and its tab when docked
  s32 z;
} ek_ui_window_t;
bool ek_ui_window_begin(ek_ui_t *ui, sp_str_t title, const ek_ui_window_t *desc);
void ek_ui_window_end(ek_ui_t *ui);
// The block runs only while the window shows (end is called either way).
#define EK_UI_WINDOW(ui, title, ...)                                                                          \
  for (int EK_SCOPE_VAR(ek_ui_show_) = ek_ui_window_begin((ui), sp_str_lit(title), &(ek_ui_window_t){ __VA_ARGS__ }), \
           EK_SCOPE_VAR(ek_ui_once_) = 0;                                                                     \
       !EK_SCOPE_VAR(ek_ui_once_); EK_SCOPE_VAR(ek_ui_once_) = 1, ek_ui_window_end(ui))                        \
    if (EK_SCOPE_VAR(ek_ui_show_))

// Docking: a dockspace fills its place in the layout with a tree of splits
// whose leaves hold windows as tabs. Drag a window's title (or a tab) onto a
// dockspace and drop it in the middle (a tab) or on a side (a split); drag a
// tab out to float it again. Splitters between panels resize them. The
// arrangement lives in the UI, by the windows' titles.
typedef enum { EK_UI_DOCK_CENTER = 0, EK_UI_DOCK_LEFT, EK_UI_DOCK_RIGHT, EK_UI_DOCK_TOP, EK_UI_DOCK_BOTTOM } ek_ui_dock_side_t;
void ek_ui_dockspace(ek_ui_t *ui, sp_str_t key, const ek_ui_box_desc_t *desc);
bool ek_ui_dockspace_empty(ek_ui_t *ui, sp_str_t key);
// Arrange from code (a first layout): window into the space, splitting the
// side of the leaf that holds `beside` (empty: the whole space) by ratio.
void ek_ui_dock_window(ek_ui_t *ui, sp_str_t space, sp_str_t window, sp_str_t beside, ek_ui_dock_side_t side, f32 ratio);
// A docked window's tab to the front of its panel, with the focus (it shows from the next frame). False when it isn't
// docked.
bool ek_ui_window_show(ek_ui_t *ui, sp_str_t title);
// Whether the window has the focus: docked, its panel does (a press inside it or its tab); floating, it is the one
// last pressed.
bool ek_ui_window_focused(ek_ui_t *ui, sp_str_t title);

// The windows' arrangement as text (docked splits, ratios and tabs; floating
// places, sizes, collapsed), to keep between runs: save it, write it with
// ek_save_write; at start, ek_ui_windows_load what was read (before the first
// windows are built). False when the text is not one (nothing changes).
sp_str_t ek_ui_windows_save(ek_ui_t *ui, ek_arena_t *arena);
bool     ek_ui_windows_load(ek_ui_t *ui, sp_str_t text);

// An on-screen keyboard for text fields: opened when a field is started from
// a gamepad (or whenever one starts editing: touch screens). The d-pad moves
// over its keys, south types, west deletes, the shoulders move the caret,
// east closes it; the mouse and touch press keys too. It lies at the lower
// edge, or at the upper one where the field would be under it.
typedef enum { EK_UI_KEYBOARD_GAMEPAD = 0, EK_UI_KEYBOARD_ALWAYS, EK_UI_KEYBOARD_NEVER } ek_ui_keyboard_mode_t;
void ek_ui_set_keyboard(ek_ui_t *ui, ek_ui_keyboard_mode_t mode);
bool ek_ui_keyboard_open(ek_ui_t *ui);

// The keyboard and gamepad focus on a box (a menu's first button), its ring showing.
void ek_ui_set_focus(ek_ui_t *ui, ek_ui_box_t *box);

// Tables: a header of columns (drag an edge to resize it, double click to
// reset; click to sort), then rows of cells. Sorting is the program's: read
// ek_ui_table_sort and order your rows when it changed. A body height makes it
// scroll; ek_ui_table_rows then names the rows in view, so a table of a
// million rows builds only those (the rest is space).
typedef struct {
  const char *name;
  f32 width;          // logical pixels at first; 0: shares what is left
  bool no_sort;
  bool no_resize;
} ek_ui_column_t;
typedef struct {
  f32 height;         // the body's, logical pixels (it scrolls); 0: as tall as its rows
  f32 row_height;     // logical pixels; 0: a control's and a little
  bool no_stripes;
} ek_ui_table_t;
typedef struct {
  u32 column;         // sorted by this column...
  bool descending;    // ...this way
  bool sorted;        // a column was clicked at some point (else: the program's own order)
  bool changed;       // this frame: sort your rows
} ek_ui_sort_t;
void ek_ui_table_begin(ek_ui_t *ui, sp_str_t key, const ek_ui_column_t *columns, u32 count, const ek_ui_table_t *opts);
ek_ui_sort_t ek_ui_table_sort(ek_ui_t *ui);                          // the table being built
void ek_ui_table_rows(ek_ui_t *ui, u32 count, u32 *first, u32 *last); // build rows [first, last) only
void ek_ui_table_show_row(ek_ui_t *ui, u32 row);                     // scroll row (in your order) into view
ek_ui_signal_t ek_ui_table_row(ek_ui_t *ui, u64 id, bool selected);  // a row: then a cell per column
void ek_ui_table_cell(ek_ui_t *ui);                                   // the next cell: widgets go in it
void ek_ui_table_end(ek_ui_t *ui);

// A file dialog (desktop: the file system through ek_fs; elsewhere it says
// there is none): a modal with the folder's path, its files and folders
// (folders first, filtered by extension), and the name. The state is the
// program's: it holds the listing.
// Math formula widget (host side, api/ek_latex_api.c): measures and draws a
// LaTeX formula inline inside any UI box, respecting UI DPI scale.
void ek_ui_latex(ek_ui_t *ui, sp_str_t key, sp_str_t tex, f32 size, ek_color_t color);

#define EK_UI_FILES 512u
typedef struct {
  bool save;            // a save dialog: any name may be typed; else an existing file is picked
  const char *filter;   // extensions without dots, ';'-separated ("png;jpg"); NULL: every file
  c8 dir[512];          // the folder shown (empty: the working directory)
  c8 name[256];         // the file's name
  c8 path[1024];        // the chosen file, when ek_ui_file_dialog returns true
  // The dialog's own:
  struct { c8 name[96]; bool is_dir; u64 size; } entries[EK_UI_FILES];
  u32 count, selected;
  c8 listed[512];       // the folder the listing is of
  c8 dir_edit[512];
} ek_ui_file_dialog_t;
void ek_ui_file_dialog_open(ek_ui_t *ui, sp_str_t title, ek_ui_file_dialog_t *fd);
bool ek_ui_file_dialog(ek_t *e, ek_ui_t *ui, sp_str_t title, ek_ui_file_dialog_t *fd); // true once, when chosen

// ---------------------------------------------------------------------------
// The core without the engine (tests, other hosts): a UI over a host's text
// metrics, fed an input snapshot each frame, laid out by ek_ui_frame_end.

// Text metrics in pixels: the size of text (wrapped at wrap pixels, 0: no
// wrapping), where the caret before byte index goes (its line's top left),
// and the byte index nearest a point (pixels from the text's top left).
typedef struct {
  ek_vec2_t (*measure)(void *user, sp_str_t text, ek_font_t font, f32 size, f32 wrap);
  ek_vec2_t (*caret)(void *user, sp_str_t text, ek_font_t font, f32 size, f32 wrap, u32 index);
  u32 (*hit)(void *user, sp_str_t text, ek_font_t font, f32 size, f32 wrap, ek_vec2_t point);
  f32 (*line_height)(void *user, ek_font_t font, f32 size);
  void *user;
} ek_ui_host_t;

typedef struct {
  ek_vec2_t mouse;        // pixels
  bool mouse_down[3];     // left, right, middle: held
  bool mouse_pressed[3];  // went down this frame
  bool mouse_released[3];
  bool mouse_moved;       // (navigation hides its ring until keys are used again)
  ek_vec2_t wheel;        // notches
  sp_str_t text;          // typed this frame
  u32 mods;               // EK_MOD_*
  u32 keys;               // EK_UI_KEY_* pressed or repeated this frame
  u32 nav;                // EK_UI_NAV_* this frame (keys and gamepad, repeats included)
  bool nav_gamepad;       // the nav input came from a gamepad
  f32 dt;
  ek_vec2_t size;         // the UI's area, pixels
  f32 scale;
} ek_ui_input_t;

enum {
  EK_UI_KEY_LEFT = 1u << 0, EK_UI_KEY_RIGHT = 1u << 1, EK_UI_KEY_UP = 1u << 2, EK_UI_KEY_DOWN = 1u << 3,
  EK_UI_KEY_HOME = 1u << 4, EK_UI_KEY_END = 1u << 5, EK_UI_KEY_BACKSPACE = 1u << 6, EK_UI_KEY_DELETE = 1u << 7,
  EK_UI_KEY_ENTER = 1u << 8, EK_UI_KEY_TAB = 1u << 9, EK_UI_KEY_ESCAPE = 1u << 10, EK_UI_KEY_SELECT_ALL = 1u << 11,
  EK_UI_KEY_COPY = 1u << 12, EK_UI_KEY_PASTE = 1u << 13, EK_UI_KEY_CUT = 1u << 14, EK_UI_KEY_UNDO = 1u << 15,
  EK_UI_KEY_REDO = 1u << 16, EK_UI_KEY_PAGE_UP = 1u << 17, EK_UI_KEY_PAGE_DOWN = 1u << 18,
};

enum {
  EK_UI_NAV_UP = 1u << 0, EK_UI_NAV_DOWN = 1u << 1, EK_UI_NAV_LEFT = 1u << 2, EK_UI_NAV_RIGHT = 1u << 3,
  EK_UI_NAV_NEXT = 1u << 4,     // Tab
  EK_UI_NAV_PREV = 1u << 5,     // Shift+Tab
  EK_UI_NAV_ACTIVATE = 1u << 6, // Enter, Space, the pad's south button
  EK_UI_NAV_CANCEL = 1u << 7,   // Escape, the pad's east button
  EK_UI_NAV_MENU = 1u << 8,     // the context menu key, the pad's west button
  EK_UI_NAV_TAB_NEXT = 1u << 9, // Ctrl+Tab, the right shoulder
  EK_UI_NAV_TAB_PREV = 1u << 10,
};

ek_ui_t *ek_ui_create(ek_arena_t *arena, const ek_ui_host_t *host);
void     ek_ui_frame_begin(ek_ui_t *ui, const ek_ui_input_t *input);
void     ek_ui_frame_end(ek_ui_t *ui); // layout; boxes not built this frame are dropped

// A laid-out box, for a host (and skins) to draw. Valid until the next ek_ui_frame_begin.
struct ek_ui_draw_item {
  ek_ui_box_t *box;
  ek_ui_kind_t kind;
  ek_rect_t rect, clip;          // pixels; clip: the visible part of the screen for it (a clip box's draw: inside it)
  const ek_ui_box_desc_t *desc;  // lengths in pixels
  sp_str_t text;                 // its text, if a text box
  ek_ui_text_style_t text_style; // resolved: font, pixel size, colour
  f32 wrap;                      // the width the text was wrapped at (pixels); 0: one line
  f32 hot, active, focus;        // animated 0..1
  bool nav_focus;                // the navigation ring is on it (and showing)
  bool selected, disabled;
  const ek_ui_theme_t *theme;    // the theme it was built under
  f32 scale;
  ek_vec2_t mouse;
  f32 alpha;                     // opacity to draw at (a popup fading in): multiply every colour by it
};
u32 ek_ui_draw_items(ek_ui_t *ui, const ek_ui_draw_item_t **items);
// Clipboard text the host gives the UI (paste: after ek_ui_frame_begin, for
// this frame; copied) and takes from it (copy, cut).
void     ek_ui_set_clipboard_in(ek_ui_t *ui, sp_str_t text);
sp_str_t ek_ui_clipboard_out(ek_ui_t *ui); // empty when nothing was copied this frame
void     ek_ui_copy_text(ek_ui_t *ui, sp_str_t text); // puts text on the clipboard, as a field's Ctrl+C does
// Where an IME's candidate window should go: the caret of the text field
// being edited (pixels). False when none is.
bool     ek_ui_ime_rect(ek_ui_t *ui, ek_rect_t *out);
ek_cursor_t ek_ui_cursor(ek_ui_t *ui); // the mouse shape the UI asks for

#endif
