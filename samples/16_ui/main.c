// Sample 16: the UI as a developer tool. A menu bar, a toolbar, a dockspace
// with panels as tabs (drag a tab out to float it, drag a window's title onto
// a panel to dock it: middle for a tab, a side for a split; drag the splitters),
// every widget, a layout lab (text wrapping in a box you resize, its sizes
// live), text editing, a tree with context menus, an inspector with tabs that
// have icons, a console, icons and images, a modal and the file dialog.
// Keyboard: Tab moves the focus, arrows too once it shows, Enter or Space
// presses, Escape backs out. A gamepad: d-pad or stick, south presses, east
// backs out, shoulders switch tabs.
//
//   F1 dark / light / warm theme   Esc closes menus and dialogs
#include "ek.h"

#define LOG_LINES 64

#define ENTITIES 10000u

typedef struct {
  // Widgets
  f32 volume, speed, ratio;
  s32 count;
  bool vsync, grid, snap, live;
  u32 quality, mode;
  ek_color_t tint, sky;
  c8 name[64];
  c8 notes[2048];
  c8 search[64];
  c8 command[128];
  // Layout lab
  ek_vec2_t lab; // the resizable box's size
  // Hierarchy and inspector
  u32 selected;
  f32 pos[3], rot, scl;
  f32 rough;
  u32 shader;
  c8 script[1024];
  // Console
  c8 lines[LOG_LINES][128];
  u8 level[LOG_LINES];
  u32 line_count;
  // Entities: a table of many rows, sorted by the clicked column
  u32 entity_kind[ENTITIES];
  f32 entity_hp[ENTITIES], entity_x[ENTITIES], entity_y[ENTITIES];
  u32 order[ENTITIES];
  u32 entity_selected;
  // Windows
  bool show[9];
  ek_request_t layout_load;
  bool layout_loaded;
  ek_ui_t *ui;
  u32 theme;
  bool playing;
  ek_texture_t photo;
  ek_svg_t badge;
  ek_ui_file_dialog_t open_dialog, save_dialog;
  c8 status[256];
  f32 t;
} tool_t;

enum { P_WIDGETS, P_LAYOUT, P_TEXT, P_GALLERY, P_HIERARCHY, P_INSPECTOR, P_CONSOLE, P_NOTES, P_ENTITIES };
static const char *const entity_kinds[6] = { "player", "enemy", "pickup", "light", "camera", "trigger" };

static void log_line(tool_t *s, u8 level, const char *text) {
  u32 i = s->line_count < LOG_LINES ? s->line_count++ : LOG_LINES - 1u;
  if (s->line_count == LOG_LINES) EK_MEM_MOVE(s->lines, s->lines[1], sizeof(s->lines[0]) * (LOG_LINES - 1u)), EK_MEM_MOVE(s->level, s->level + 1, LOG_LINES - 1u);
  u32 n = 0;
  while (text[n] && n + 1u < sizeof(s->lines[0])) {
    s->lines[i][n] = text[n];
    n++;
  }
  s->lines[i][n] = 0;
  s->level[i] = level;
}

static void set_text(c8 *dst, u32 cap, const char *src) {
  u32 n = 0;
  while (src[n] && n + 1u < cap) {
    dst[n] = src[n];
    n++;
  }
  dst[n] = 0;
}

static ek_texture_t make_photo(ek_t *e) {
  enum { W = 96, H = 64 };
  u8 *px = EK_PUSH_ARRAY(ek_arena(e), u8, W * H * 4);
  for (u32 y = 0; y < H; y++) {
    for (u32 x = 0; x < W; x++) {
      u8 *p = px + (y * W + x) * 4u;
      bool check = ((x / 12u) + (y / 12u)) & 1u;
      p[0] = (u8)(60 + x * 2u);
      p[1] = (u8)(80 + y * 2u);
      p[2] = (u8)(220 - x);
      if (check) p[0] = (u8)(p[0] * 3u / 4u), p[1] = (u8)(p[1] * 3u / 4u), p[2] = (u8)(p[2] * 3u / 4u);
      p[3] = 255;
    }
  }
  return ek_texture_create(e, W, H, px);
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 16 ui", .width = 1280, .height = 780, .resizable = true })) return NULL;
  tool_t *s = EK_PUSH(ek_arena(e), tool_t);
  s->volume = 0.7f;
  s->speed = 2.5f;
  s->ratio = 0.35f;
  s->count = 12;
  s->vsync = s->grid = true;
  s->quality = 1;
  s->tint = EK_COLOR(0x23, 0x92, 0xeb, 255);
  s->sky = EK_COLOR(120, 170, 255, 255);
  set_text(s->name, sizeof(s->name), "Ada Lovelace");
  set_text(s->notes, sizeof(s->notes),
           "Notes wrap to the box's width. Select with the mouse or shift and the arrows, ctrl moves by words, "
           "ctrl+z undoes and ctrl+shift+z redoes.\nNew lines with Enter.");
  set_text(s->script, sizeof(s->script), "fn update(dt) {\n  pos.x += speed * dt\n}\n");
  s->lab = (ek_vec2_t){ 320, 180 };
  s->pos[0] = 1.5f;
  s->scl = 1.0f;
  s->rough = 0.4f;
  for (u32 i = 0; i < 9; i++) s->show[i] = true;
  ek_rng_t rng = ek_rng_seed(16, 1);
  for (u32 i = 0; i < ENTITIES; i++) {
    s->order[i] = i;
    s->entity_kind[i] = ek_rng_u32(&rng) % 6u;
    s->entity_hp[i] = (f32)(ek_rng_u32(&rng) % 101u) / 100.0f;
    s->entity_x[i] = (f32)(ek_rng_u32(&rng) % 20000u) / 10.0f - 1000.0f;
    s->entity_y[i] = (f32)(ek_rng_u32(&rng) % 20000u) / 10.0f - 1000.0f;
  }
  // The windows' arrangement from the last run (docked panels, floating places).
  ek_save_set_app(e, "ek", "16_ui");
  s->layout_load = ek_save_read(e, "ui_windows");
  s->photo = make_photo(e);
  s->badge = ek_svg_load(e, "data/16_ui/badge.svg");
  s->save_dialog.save = true;
  s->open_dialog.filter = "svg;png;ttf;wav;ogg;qoa";
  log_line(s, 0, "ek ui: docked panels, drag tabs out to float them");
  log_line(s, 1, "warning: the gamepad drives the focus too");
  log_line(s, 2, "error: nothing is wrong, this is a sample");
  return s;
}

// ---------------------------------------------------------------------------

static void panel_widgets(ek_ui_t *ui, tool_t *s) {
  ek_ui_heading(ui, sp_str_lit("Buttons"));
  EK_UI_ROW(ui) {
    if (ek_ui_button(ui, sp_str_lit("Button")).clicked) log_line(s, 0, "clicked: Button");
    if (ek_ui_button_accent(ui, sp_str_lit("Primary")).clicked) log_line(s, 0, "clicked: Primary");
    ek_ui_signal_t gear = ek_ui_button_icon(ui, sp_str_lit("##gear"), EK_UI_ICON_GEAR, (sp_str_t){0});
    ek_ui_tooltip(ui, gear, sp_str_lit("An icon button, with a tooltip"));
    ek_ui_button_icon(ui, sp_str_lit("##save"), EK_UI_ICON_FILE, sp_str_lit("Save"));
    EK_UI_DISABLED_IF(ui, true) ek_ui_button(ui, sp_str_lit("Disabled"));
  }
  ek_ui_heading(ui, sp_str_lit("Choices"));
  EK_UI_ROW(ui) {
    ek_ui_checkbox(ui, sp_str_lit("Vsync"), &s->vsync);
    ek_ui_checkbox(ui, sp_str_lit("Grid"), &s->grid);
    ek_ui_toggle(ui, sp_str_lit("Snap"), &s->snap);
    ek_ui_toggle(ui, sp_str_lit("Live"), &s->live);
  }
  EK_UI_ROW(ui) {
    ek_ui_radio(ui, sp_str_lit("Low"), &s->quality, 0);
    ek_ui_radio(ui, sp_str_lit("Medium"), &s->quality, 1);
    ek_ui_radio(ui, sp_str_lit("High"), &s->quality, 2);
  }
  const char *modes[] = { "Windowed", "Borderless", "Fullscreen", "Headless (tests)" };
  if (ek_ui_dropdown(ui, sp_str_lit("Mode"), modes, 4, &s->mode).changed) log_line(s, 0, "mode changed");
  ek_ui_heading(ui, sp_str_lit("Values"));
  ek_ui_slider(ui, sp_str_lit("Volume"), &s->volume, 0.0f, 1.0f);
  ek_ui_drag_f32(ui, sp_str_lit("Speed"), &s->speed, 0.01f, 0.0f, 10.0f);
  ek_ui_drag_s32(ui, sp_str_lit("Count"), &s->count, 0.2f, 0, 100);
  EK_UI_ROW(ui) {
    ek_ui_color(ui, sp_str_lit("Tint"), &s->tint);
    ek_ui_color(ui, sp_str_lit("Sky"), &s->sky);
  }
  ek_ui_progress(ui, s->volume);
  if (ek_ui_collapsing(ui, sp_str_lit("A collapsing section"), false)) {
    ek_ui_text_weak(ui, sp_str_lit("Its contents only exist while it is open: nothing is built for closed sections."));
    ek_ui_slider(ui, sp_str_lit("Ratio"), &s->ratio, 0.0f, 1.0f);
  }
}

// A box the mouse resizes, text wrapping inside it, its sizes as they come out.
static void panel_layout(ek_ui_t *ui, tool_t *s) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_text_weak(ui, sp_str_lit("Drag the corner: the paragraph wraps to the box, the three bars fit, grow and take 30%."));
  ek_ui_box_t *lab = ek_ui_box_begin(ui, sp_str_lit("lab"), &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(s->lab.x), .height = EK_UI_FIXED(s->lab.y), .direction = EK_UI_COLUMN, .padding = EK_UI_PAD(10),
    .gap = 8, .background = t->field, .border = t->accent, .border_width = 1, .radius = t->radius, .clip = true });
  ek_ui_text_box(ui, (sp_str_t){0},
                 sp_str_lit("The quick brown fox jumps over the lazy dog. Pack my box with five dozen liquor jugs: "
                            "every line here is laid out again each frame at the box's width."), NULL, NULL);
  ek_ui_box_t *bars[3];
  const char *names[3] = { "fit", "grow", "30%" };
  ek_ui_size_t widths[3] = { EK_UI_FIT(), EK_UI_GROW(), EK_UI_PERCENT(0.3f) };
  for (u32 i = 0; i < 3; i++) {
    EK_UI_ROW(ui, .width = EK_UI_GROW()) {
      bars[i] = ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
        .width = widths[i], .height = EK_UI_FIXED(20), .padding = EK_UI_PAD_XY(6, 0), .align_y = EK_UI_ALIGN_CENTER,
        .background = ek_ui_mix(t->accent, t->background, 0.3f * (f32)i), .radius = 3 });
      ek_ui_text_box(ui, (sp_str_t){0}, sp_cstr_as_str(names[i]), &(ek_ui_text_style_t){ .color = t->accent_text }, &(ek_ui_box_desc_t){ .flags = EK_UI_NO_WRAP });
      ek_ui_box_end(ui);
    }
  }
  (void)bars;
  // Its size, live, in its top right corner.
  ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
    .padding = EK_UI_PAD_XY(6, 2), .background = t->accent, .radius = 3,
    .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_RIGHT_TOP, .to = EK_UI_RIGHT_TOP, .offset = { -4, 4 } } });
  c8 dims[48];
  sp_str_r d = sp_fmt_buf(dims, sizeof(dims), "{} x {}", sp_fmt_uint((u64)s->lab.x), sp_fmt_uint((u64)s->lab.y));
  if (!d.err) ek_ui_text_box(ui, (sp_str_t){0}, d.value, &(ek_ui_text_style_t){ .color = t->accent_text, .size = t->font_size - 2 }, NULL);
  ek_ui_box_end(ui);
  // The corner handle.
  ek_ui_box_t *grip = ek_ui_box_begin(ui, sp_str_lit("grip"), &(ek_ui_box_desc_t){
    .width = EK_UI_FIXED(16), .height = EK_UI_FIXED(16), .icon = EK_UI_ICON_GRIP, .icon_t = 1, .icon_color = t->accent,
    .flags = EK_UI_CLICKABLE | EK_UI_NAV, .cursor = EK_CURSOR_RESIZE_NWSE,
    .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_RIGHT_BOTTOM, .to = EK_UI_RIGHT_BOTTOM } });
  ek_ui_signal_t g = ek_ui_signal(ui, grip);
  if (g.down) {
    s->lab.x = EK_CLAMP(s->lab.x + g.drag.x / ek_ui_scale(ui), 120.0f, 900.0f);
    s->lab.y = EK_CLAMP(s->lab.y + g.drag.y / ek_ui_scale(ui), 90.0f, 600.0f);
  }
  ek_ui_box_end(ui);
  ek_ui_box_end(ui);
  (void)lab;
  // Alignment: where children sit in a box.
  ek_ui_heading(ui, sp_str_lit("Alignment"));
  EK_UI_ROW(ui) {
    for (u32 y = 0; y < 3; y++) {
      for (u32 x = 0; x < 3; x++) {
        ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){
          .width = EK_UI_FIXED(44), .height = EK_UI_FIXED(44), .padding = EK_UI_PAD(4), .background = t->field,
          .border = t->border, .border_width = 1, .radius = 3, .align_x = (ek_ui_align_t)x, .align_y = (ek_ui_align_t)y });
        ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(12), .height = EK_UI_FIXED(12), .background = t->accent, .radius = 2 });
        ek_ui_box_end(ui);
        ek_ui_box_end(ui);
      }
    }
  }
}

static void panel_text(ek_ui_t *ui, tool_t *s) {
  ek_ui_label(ui, sp_str_lit("Name"));
  ek_ui_text_field(ui, sp_str_lit("Your name##name"), s->name, sizeof(s->name));
  ek_ui_label(ui, sp_str_lit("Notes (they wrap; ctrl+z, ctrl+arrows, shift selects)"));
  ek_ui_text_area(ui, sp_str_lit("Notes##notes"), s->notes, sizeof(s->notes), 170);
  ek_ui_text_weak(ui, sp_str_lit("Text fields take the keyboard when clicked (or activated with Enter or a pad's south "
                                 "button); the IME's window follows the caret."));
}

static const char *const icon_names[EK_UI_ICON_COUNT] = {
  "", "check", "dot", "chevron", "close", "plus", "minus", "menu", "search", "folder", "file", "play", "pause", "stop",
  "up", "down", "left", "right", "grip", "gear", "star", "home", "eye", "cube", "image", "text", "console", "square",
  "heart", "info", "warning",
};

static void panel_gallery(ek_ui_t *ui, tool_t *s) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_heading(ui, sp_str_lit("Icons (shapes: crisp at any size)"));
  const char *const *names = icon_names;
  for (u32 row = 1; row < EK_UI_ICON_COUNT; row += 6) {
    EK_UI_ROW(ui) {
      for (u32 i = row; i < row + 6 && i < EK_UI_ICON_COUNT; i++) {
        EK_UI_BOX(ui, "", .width = EK_UI_FIXED(72), .direction = EK_UI_COLUMN, .align_x = EK_UI_ALIGN_CENTER, .gap = 3, .padding = EK_UI_PAD(4)) {
          ek_ui_icon(ui, (ek_ui_icon_t)i, 22, t->text);
          ek_ui_text_box(ui, (sp_str_t){0}, sp_cstr_as_str(names[i]), &(ek_ui_text_style_t){ .color = t->text_weak, .size = 11 }, NULL);
        }
      }
    }
  }
  ek_ui_heading(ui, sp_str_lit("Images"));
  EK_UI_ROW(ui) {
    ek_ui_image(ui, sp_str_lit("photo"), (ek_ui_image_t){ .texture = s->photo }, (ek_vec2_t){ 120, 80 }, 12);
    ek_ui_image(ui, sp_str_lit("avatar"), (ek_ui_image_t){ .texture = s->photo, .src = { 24, 8, 48, 48 } }, (ek_vec2_t){ 64, 64 }, 32);
    ek_ui_image(ui, sp_str_lit("badge"), (ek_ui_image_t){ .svg = s->badge }, (ek_vec2_t){ 80, 80 }, 0);
    ek_ui_image(ui, sp_str_lit("badge2"), (ek_ui_image_t){ .svg = s->badge }, (ek_vec2_t){ 40, 40 }, 0);
  }
}

static void panel_hierarchy(ek_ui_t *ui, tool_t *s) {
  ek_ui_text_field(ui, sp_str_lit("Search##hsearch"), s->search, sizeof(s->search));
  u32 id = 0;
#define NODE(label_, icon_, leaf_, open_) \
  (ek_ui_tree_node(ui, sp_str_lit(label_), &(ek_ui_tree_t){ .icon = (icon_), .leaf = (leaf_), .open_by_default = (open_), .selected = s->selected == ++id }))
#define PICK()                                                                                     \
  do {                                                                                             \
    ek_ui_signal_t sig_ = ek_ui_tree_signal(ui);                                                   \
    if (sig_.clicked) s->selected = id;                                                            \
    if (ek_ui_context_begin(ui, sig_)) {                                                           \
      if (ek_ui_menu_item(ui, sp_str_lit("Rename"), &(ek_ui_menu_item_t){ .shortcut = "F2" })) log_line(s, 0, "rename"); \
      if (ek_ui_menu_item(ui, sp_str_lit("Duplicate"), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+D" })) log_line(s, 0, "duplicate"); \
      ek_ui_separator(ui);                                                                         \
      if (ek_ui_menu_item(ui, sp_str_lit("Delete"), &(ek_ui_menu_item_t){ .icon = EK_UI_ICON_CLOSE })) log_line(s, 2, "deleted (not really)"); \
      ek_ui_context_end(ui);                                                                       \
    }                                                                                              \
  } while (0)
  bool scene = NODE("Scene", EK_UI_ICON_HOME, false, true);
  PICK();
  if (scene) {
    NODE("Camera", EK_UI_ICON_EYE, true, false);
    PICK();
    bool lights = NODE("Lights", EK_UI_ICON_STAR, false, true);
    PICK();
    if (lights) {
      NODE("Sun", EK_UI_ICON_STAR, true, false);
      PICK();
      NODE("Fill", EK_UI_ICON_STAR, true, false);
      PICK();
      ek_ui_tree_pop(ui);
    }
    bool player = NODE("Player", EK_UI_ICON_CUBE, false, false);
    PICK();
    if (player) {
      NODE("Mesh", EK_UI_ICON_CUBE, true, false);
      PICK();
      NODE("Collider", EK_UI_ICON_SQUARE, true, false);
      PICK();
      ek_ui_tree_pop(ui);
    }
    bool enemies = NODE("Enemies", EK_UI_ICON_FOLDER, false, false);
    PICK();
    if (enemies) {
      for (u32 i = 0; i < 20; i++) {
        c8 label[24];
        sp_str_r l = sp_fmt_buf(label, sizeof(label), "Enemy {}", sp_fmt_uint(i + 1u));
        if (l.err) continue;
        ek_ui_tree_node(ui, l.value, &(ek_ui_tree_t){ .icon = EK_UI_ICON_CUBE, .leaf = true, .selected = s->selected == ++id });
        PICK();
      }
      ek_ui_tree_pop(ui);
    }
    ek_ui_tree_pop(ui);
  }
#undef NODE
#undef PICK
}

static void panel_inspector(ek_ui_t *ui, tool_t *s) {
  ek_ui_labelf(ui, "Selected: node {}", sp_fmt_uint(s->selected));
  ek_ui_tab_bar_begin(ui, sp_str_lit("inspector"));
  // Forms: the labels line up in one column as wide as the widest.
  if (ek_ui_tab(ui, sp_str_lit("Transform"), &(ek_ui_tab_t){ .icon = EK_UI_ICON_CUBE })) {
    EK_UI_FORM(ui, "transform") {
      ek_ui_drag_f32(ui, sp_str_lit("X"), &s->pos[0], 0.01f, 0, 0);
      ek_ui_drag_f32(ui, sp_str_lit("Y"), &s->pos[1], 0.01f, 0, 0);
      ek_ui_drag_f32(ui, sp_str_lit("Z"), &s->pos[2], 0.01f, 0, 0);
      ek_ui_slider(ui, sp_str_lit("Rotation"), &s->rot, -180.0f, 180.0f);
      ek_ui_drag_f32(ui, sp_str_lit("Scale"), &s->scl, 0.01f, 0.01f, 100.0f);
      EK_UI_FORM_ROW(ui, "Visible") ek_ui_toggle(ui, sp_str_lit("##visible"), &s->live);
    }
    ek_ui_tab_end(ui);
  }
  if (ek_ui_tab(ui, sp_str_lit("Material"), &(ek_ui_tab_t){ .icon = EK_UI_ICON_IMAGE })) {
    EK_UI_FORM(ui, "material") {
      EK_UI_FORM_ROW(ui, "Albedo") ek_ui_color(ui, sp_str_lit("##albedo"), &s->tint);
      const char *shaders[] = { "Unlit", "Lit", "Toon", "Water" };
      ek_ui_dropdown(ui, sp_str_lit("Shader"), shaders, 4, &s->shader);
      ek_ui_slider(ui, sp_str_lit("Roughness"), &s->rough, 0.0f, 1.0f);
      ek_ui_text_field(ui, sp_str_lit("Name##matname"), s->name, sizeof(s->name));
    }
    ek_ui_tab_end(ui);
  }
  if (ek_ui_tab(ui, sp_str_lit("Script"), &(ek_ui_tab_t){ .icon = EK_UI_ICON_TEXT })) {
    ek_ui_text_area(ui, sp_str_lit("##script"), s->script, sizeof(s->script), 140);
    ek_ui_tab_end(ui);
  }
  ek_ui_tab_bar_end(ui);
}

static void panel_console(ek_ui_t *ui, tool_t *s) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  ek_ui_box_t *list = ek_ui_list_begin(ui, sp_str_lit("log"), 0);
  ek_ui_box_desc(list)->height = EK_UI_GROW(.min = 60 * ek_ui_scale(ui));
  ek_ui_box_desc(list)->scroll_y = true;
  ek_ui_box_desc(list)->clip = true;
  for (u32 i = 0; i < s->line_count; i++) {
    ek_color_t c = s->level[i] == 2 ? t->text_bad : s->level[i] == 1 ? EK_COLOR(220, 180, 70, 255) : t->text;
    ek_ui_text_box(ui, (sp_str_t){0}, sp_cstr_as_str(s->lines[i]), &(ek_ui_text_style_t){ .color = c, .font = t->mono_font }, NULL);
  }
  ek_ui_list_end(ui);
  EK_UI_ROW(ui, .width = EK_UI_GROW()) {
    ek_ui_icon(ui, EK_UI_ICON_CONSOLE, 16, t->text_weak);
    ek_ui_signal_t f = ek_ui_text_field(ui, sp_str_lit("Type a command and press Enter##cmd"), s->command, sizeof(s->command));
    if (f.changed && !f.focused && s->command[0]) {
      log_line(s, 0, s->command);
      s->command[0] = 0;
      ek_ui_scroll_to(list, (ek_vec2_t){ 0, 1e9f });
    }
  }
}

// ---------------------------------------------------------------------------

// A table of 10 000 rows: only the ones in view are built (ek_ui_table_rows);
// a click on a column's header sorts them (the sample's own sort, by key).
static void sort_entities(tool_t *s, ek_ui_sort_t sort, ek_arena_t *arena) {
  u64 *keys = EK_PUSH_ARRAY(arena, u64, ENTITIES), *tmp_keys = EK_PUSH_ARRAY(arena, u64, ENTITIES);
  u32 *tmp = EK_PUSH_ARRAY(arena, u32, ENTITIES);
  for (u32 i = 0; i < ENTITIES; i++) {
    f32 v = sort.column == 2 ? s->entity_hp[i] : sort.column == 3 ? s->entity_x[i] : s->entity_y[i];
    u64 k = sort.column == 0 ? i : sort.column == 1 ? (u64)s->entity_kind[i] << 32 | i : (u64)ek_sort_f32_key(v) << 32 | i;
    keys[i] = sort.descending ? ~k : k;
    s->order[i] = i;
  }
  ek_sort_u64(keys, s->order, tmp_keys, tmp, ENTITIES, 0, 64);
}

static void panel_entities(ek_t *e, ek_ui_t *ui, tool_t *s) {
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  const ek_ui_column_t columns[5] = {
    { .name = "Name", .width = 130 }, { .name = "Kind", .width = 90 }, { .name = "Health", .width = 120 },
    { .name = "X", .width = 80 }, { .name = "Y" },
  };
  ek_ui_table_begin(ui, sp_str_lit("entities"), columns, 5, &(ek_ui_table_t){ .height = 260 });
  ek_ui_sort_t sort = ek_ui_table_sort(ui);
  if (sort.changed) {
    ek_temp_t tmp = ek_scratch_begin(NULL);
    sort_entities(s, sort, tmp.arena);
    ek_temp_end(tmp);
  }
  u32 first, last;
  ek_ui_table_rows(ui, ENTITIES, &first, &last);
  const ek_color_t kind_colors[6] = { t->accent, t->text_bad, t->text_good, EK_COLOR(230, 190, 80, 255), t->text_link, t->text_weak };
  for (u32 r = first; r < last; r++) {
    u32 i = s->order[r];
    if (ek_ui_table_row(ui, i, s->entity_selected == i).clicked) s->entity_selected = i;
    ek_ui_table_cell(ui);
    ek_ui_labelf(ui, "entity_{}", sp_fmt_uint(i));
    ek_ui_table_cell(ui);
    ek_ui_text_colored(ui, sp_cstr_as_str(entity_kinds[s->entity_kind[i]]), kind_colors[s->entity_kind[i]]);
    ek_ui_table_cell(ui);
    ek_ui_progress(ui, s->entity_hp[i]);
    ek_ui_table_cell(ui);
    ek_ui_labelf(ui, "{:.1}", sp_fmt_float((f64)s->entity_x[i]));
    ek_ui_table_cell(ui);
    ek_ui_labelf(ui, "{:.1}", sp_fmt_float((f64)s->entity_y[i]));
  }
  ek_ui_table_end(ui);
  ek_ui_labelf(ui, "{} rows, {} built; selected entity_{}", sp_fmt_uint(ENTITIES), sp_fmt_uint(last - first), sp_fmt_uint(s->entity_selected));
  (void)e;
}

static ek_ui_theme_t theme_of(ek_t *e, u32 which) {
  ek_ui_theme_t t = which == 1 ? ek_ui_theme_light() : ek_ui_theme_dark();
  t.mono_font = ek_font_builtin(e, EK_FONT_MONO);
  if (which == 2) { // warm: the same widgets, another design in a few lines
    t.accent = t.focus_border = EK_COLOR(240, 140, 60, 255);
    t.focus_overlay = EK_COLOR(240, 140, 60, 0x18);
    t.background = EK_COLOR(34, 28, 26, 255);
    t.background_alt = EK_COLOR(44, 36, 32, 255);
    t.background_pop = EK_COLOR(70, 52, 40, 255);
    t.field = EK_COLOR(24, 20, 18, 255);
    t.button = EK_COLOR(56, 46, 40, 255);
    t.border = EK_COLOR(84, 66, 56, 255);
    t.radius = 8;
    t.window_radius = 12;
    t.font_size = 15;
  }
  return t;
}

void ek_game_frame(ek_t *e, void *state) {
  tool_t *s = state;
  s->t += ek_frame_dt(e);
  ek_draw_begin(e);
  ek_ui_t *ui = ek_ui(e);
  s->ui = ui;
  // Last run's arrangement, when its read lands (a frame or two in).
  if (s->layout_load.v && ek_request_status(e, s->layout_load) != EK_REQUEST_PENDING) {
    ek_temp_t tmp = ek_scratch_begin(NULL);
    sp_mem_slice_t bytes = {0};
    if (ek_request_take(e, s->layout_load, tmp.arena, &bytes) == EK_OK) {
      s->layout_loaded = ek_ui_windows_load(ui, (sp_str_t){ (const c8 *)bytes.data, (u32)bytes.len });
    }
    ek_temp_end(tmp);
    s->layout_load = (ek_request_t){0};
  }
  if (ek_key_pressed(e, EK_KEY_F1)) s->theme = (s->theme + 1u) % 3u;
  ek_ui_theme_t theme = theme_of(e, s->theme);
  ek_ui_set_theme(ui, &theme);
  ek_clear(e, theme.background_alt);
  const ek_ui_theme_t *t = ek_ui_theme(ui);
  // The whole window: menu bar, toolbar, dockspace, status bar.
  EK_UI_BOX(ui, "app", .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN) {
    EK_UI_MENU_BAR(ui) {
      if (ek_ui_menu_begin(ui, sp_str_lit("File"))) {
        if (ek_ui_menu_item(ui, sp_str_lit("New"), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+N", .icon = EK_UI_ICON_FILE })) log_line(s, 0, "new");
        if (ek_ui_menu_item(ui, sp_str_lit("Open..."), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+O", .icon = EK_UI_ICON_FOLDER })) {
          ek_ui_file_dialog_open(ui, sp_str_lit("Open a file"), &s->open_dialog);
        }
        if (ek_ui_menu_item(ui, sp_str_lit("Save as..."), &(ek_ui_menu_item_t){ .shortcut = "Ctrl+Shift+S" })) {
          ek_ui_file_dialog_open(ui, sp_str_lit("Save as"), &s->save_dialog);
        }
        if (ek_ui_menu_begin(ui, sp_str_lit("Recent"))) {
          ek_ui_menu_item(ui, sp_str_lit("level_01.ek"), NULL);
          ek_ui_menu_item(ui, sp_str_lit("level_02.ek"), NULL);
          ek_ui_menu_item(ui, sp_str_lit("boss.ek"), NULL);
          ek_ui_menu_end(ui);
        }
        ek_ui_separator(ui);
        if (ek_ui_menu_item(ui, sp_str_lit("Quit"), &(ek_ui_menu_item_t){ .shortcut = "Alt+F4" })) ek_quit(e);
        ek_ui_menu_end(ui);
      }
      if (ek_ui_menu_begin(ui, sp_str_lit("View"))) {
        const char *names[9] = { "Widgets", "Layout", "Text", "Gallery", "Hierarchy", "Inspector", "Console", "Notes", "Entities" };
        for (u32 i = 0; i < 9; i++) ek_ui_menu_item(ui, sp_cstr_as_str(names[i]), &(ek_ui_menu_item_t){ .checked = &s->show[i] });
        ek_ui_separator(ui);
        if (ek_ui_menu_item(ui, sp_str_lit("Reset layout"), NULL)) ek_ui_windows_load(ui, sp_str_lit("ek_ui_windows 1\n"));
        bool osk = false;
        if (ek_ui_menu_item(ui, sp_str_lit("On-screen keyboard always"), &(ek_ui_menu_item_t){ .checked = &osk })) {
          ek_ui_set_keyboard(ui, EK_UI_KEYBOARD_ALWAYS);
        }
        if (ek_ui_menu_begin(ui, sp_str_lit("Theme"))) {
          bool on[3] = { s->theme == 0, s->theme == 1, s->theme == 2 };
          if (ek_ui_menu_item(ui, sp_str_lit("Dark"), &(ek_ui_menu_item_t){ .checked = &on[0], .shortcut = "F1" })) s->theme = 0;
          if (ek_ui_menu_item(ui, sp_str_lit("Light"), &(ek_ui_menu_item_t){ .checked = &on[1] })) s->theme = 1;
          if (ek_ui_menu_item(ui, sp_str_lit("Warm"), &(ek_ui_menu_item_t){ .checked = &on[2] })) s->theme = 2;
          ek_ui_menu_end(ui);
        }
        ek_ui_menu_end(ui);
      }
      if (ek_ui_menu_begin(ui, sp_str_lit("Help"))) {
        if (ek_ui_menu_item(ui, sp_str_lit("About"), &(ek_ui_menu_item_t){ .icon = EK_UI_ICON_INFO })) ek_ui_popup_open(ui, sp_str_lit("About ek ui"), NULL);
        ek_ui_menu_end(ui);
      }
    }
    // The toolbar.
    EK_UI_BOX(ui, "toolbar", .width = EK_UI_GROW(), .height = EK_UI_FIXED(34), .padding = EK_UI_PAD_XY(6, 0), .gap = 4,
              .align_y = EK_UI_ALIGN_CENTER, .background = t->background) {
      if (ek_ui_button_icon(ui, sp_str_lit("##play"), s->playing ? EK_UI_ICON_PAUSE : EK_UI_ICON_PLAY, (sp_str_t){0}).clicked) s->playing = !s->playing;
      if (ek_ui_button_icon(ui, sp_str_lit("##stop"), EK_UI_ICON_STOP, (sp_str_t){0}).clicked) s->playing = false;
      ek_ui_separator(ui);
      ek_ui_button_icon(ui, sp_str_lit("##grid"), EK_UI_ICON_MENU, sp_str_lit("Grid"));
      ek_ui_spacer(ui);
      ek_ui_icon(ui, EK_UI_ICON_SEARCH, 14, t->text_weak);
      EK_UI_BOX(ui, "", .width = EK_UI_FIXED(220)) {
        ek_ui_text_field(ui, sp_str_lit("Search##search"), s->search, sizeof(s->search));
      }
    }
    ek_ui_dockspace(ui, sp_str_lit("main"), NULL);
    EK_UI_BOX(ui, "status", .width = EK_UI_GROW(), .height = EK_UI_FIXED(22), .padding = EK_UI_PAD_XY(8, 0),
              .align_y = EK_UI_ALIGN_CENTER, .background = t->background_alt, .gap = 12) {
      ek_ui_text_box(ui, (sp_str_t){0}, s->playing ? sp_str_lit("playing") : sp_str_lit("stopped"),
                     &(ek_ui_text_style_t){ .color = s->playing ? t->text_good : t->text_weak, .size = 12 }, NULL);
      ek_ui_text_box(ui, (sp_str_t){0}, ek_ui_wants_mouse(ui) ? sp_str_lit("UI has the mouse") : sp_str_lit("game has the mouse"),
                     &(ek_ui_text_style_t){ .color = t->text_weak, .size = 12 }, NULL);
      ek_ui_spacer(ui);
      ek_ui_text_box(ui, (sp_str_t){0}, sp_cstr_as_str(s->status), &(ek_ui_text_style_t){ .color = t->text_weak, .size = 12 }, NULL);
    }
  }
  // The first layout: panels docked from code.
  if (ek_ui_dockspace_empty(ui, sp_str_lit("main"))) {
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Widgets"), (sp_str_t){0}, EK_UI_DOCK_CENTER, 0);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Layout"), sp_str_lit("Widgets"), EK_UI_DOCK_CENTER, 0);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Text"), sp_str_lit("Widgets"), EK_UI_DOCK_CENTER, 0);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Gallery"), sp_str_lit("Widgets"), EK_UI_DOCK_CENTER, 0);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Hierarchy"), (sp_str_t){0}, EK_UI_DOCK_LEFT, 0.2f);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Inspector"), sp_str_lit("Widgets"), EK_UI_DOCK_RIGHT, 0.32f);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Console"), sp_str_lit("Widgets"), EK_UI_DOCK_BOTTOM, 0.28f);
    ek_ui_dock_window(ui, sp_str_lit("main"), sp_str_lit("Entities"), sp_str_lit("Console"), EK_UI_DOCK_CENTER, 0);
  }
  EK_UI_WINDOW(ui, "Widgets", .open = &s->show[P_WIDGETS], .icon = EK_UI_ICON_GEAR) panel_widgets(ui, s);
  EK_UI_WINDOW(ui, "Layout", .open = &s->show[P_LAYOUT], .icon = EK_UI_ICON_SQUARE) panel_layout(ui, s);
  EK_UI_WINDOW(ui, "Text", .open = &s->show[P_TEXT], .icon = EK_UI_ICON_TEXT) panel_text(ui, s);
  EK_UI_WINDOW(ui, "Gallery", .open = &s->show[P_GALLERY], .icon = EK_UI_ICON_IMAGE) panel_gallery(ui, s);
  EK_UI_WINDOW(ui, "Hierarchy", .open = &s->show[P_HIERARCHY], .icon = EK_UI_ICON_HOME) panel_hierarchy(ui, s);
  EK_UI_WINDOW(ui, "Inspector", .open = &s->show[P_INSPECTOR], .icon = EK_UI_ICON_INFO) panel_inspector(ui, s);
  EK_UI_WINDOW(ui, "Console", .open = &s->show[P_CONSOLE], .icon = EK_UI_ICON_CONSOLE) panel_console(ui, s);
  EK_UI_WINDOW(ui, "Entities", .open = &s->show[P_ENTITIES], .icon = EK_UI_ICON_CUBE, .no_scroll = true) panel_entities(e, ui, s);
  // A floating window to dock: drag its title onto a panel.
  EK_UI_WINDOW(ui, "Notes", .pos = { 760, 470 }, .width = 300, .height = 180, .resizable = true, .open = &s->show[P_NOTES],
               .icon = EK_UI_ICON_STAR) {
    ek_ui_text_weak(ui, sp_str_lit("A floating window: drag it by its title onto a docked panel to dock it, resize it by "
                                   "its edges, collapse it with the arrow. Its text wraps to its width."));
  }
  if (ek_ui_modal_begin(ui, sp_str_lit("About ek ui"), 380)) {
    ek_ui_heading(ui, sp_str_lit("ek ui"));
    ek_ui_text_weak(ui, sp_str_lit("An immediate-mode UI with a retained cache: Ryan Fleury's model, clay's layout, "
                                   "raddebugger's look, for tools and games alike."));
    EK_UI_ROW(ui, .width = EK_UI_GROW()) {
      ek_ui_spacer(ui);
      if (ek_ui_button_accent(ui, sp_str_lit("Close")).clicked) ek_ui_popup_close(ui);
    }
    ek_ui_modal_end(ui);
  }
  if (ek_ui_file_dialog(e, ui, sp_str_lit("Open a file"), &s->open_dialog)) set_text(s->status, sizeof(s->status), s->open_dialog.path);
  if (ek_ui_file_dialog(e, ui, sp_str_lit("Save as"), &s->save_dialog)) set_text(s->status, sizeof(s->status), s->save_dialog.path);
  ek_draw_end(e);
}

// The arrangement for next time (the write lands before the engine exits).
void ek_game_shutdown(ek_t *e, void *state) {
  tool_t *s = state;
  if (!s || !s->ui) return;
  ek_temp_t tmp = ek_scratch_begin(NULL);
  sp_str_t text = ek_ui_windows_save(s->ui, tmp.arena);
  ek_request_free(e, ek_save_write(e, "ui_windows", text.data, text.len));
  ek_temp_end(tmp);
}
