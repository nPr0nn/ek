// Sample 17: the same UI as a game's menu, redesigned in user code. A theme
// (colours, a bigger font, square corners) and a skin function that draws
// buttons as slanted plates with a glow, checks as diamonds, sliders as
// segments and panels with cut corners; everything else (layout, focus,
// signals) is the library's. Made for a gamepad: the focus starts on Play, the
// d-pad or stick moves it, south presses, east goes back, the shoulders switch
// the settings tabs. The keyboard works the same (arrows, Enter, Escape, Tab).
#include "ek.h"

typedef enum { SCREEN_MAIN, SCREEN_SETTINGS, SCREEN_CREDITS } screen_t;

typedef struct {
  screen_t screen, shown;
  bool focus_set;
  f32 t;
  // Settings
  bool fullscreen, vsync, subtitles, invert, vibration;
  f32 music, effects, voice, brightness, sensitivity;
  u32 resolution, difficulty;
  c8 name[32];
  u32 presses;
} game_t;

static const ek_color_t GOLD = { 255, 196, 92, 255 };
static const ek_color_t INK = { 20, 14, 36, 255 };

// ---------------------------------------------------------------------------
// The skin: draws some kinds itself, leaves the rest to the default look.

static ek_color_t fade(ek_color_t c, f32 a) {
  c.a = (u8)((f32)c.a * EK_CLAMP(a, 0.0f, 1.0f));
  return c;
}

static void glow(ek_t *e, ek_rect_t r, f32 amount, ek_color_t c) {
  if (amount <= 0.01f) return;
  c.a = (u8)(110.0f * amount);
  ek_draw_rect_pro(e, (ek_rect_t){ r.x - 6, r.y - 6, r.width + 12, r.height + 12 }, &(ek_shape_style_t){ .color = c, .softness = 18, .radius = 6 });
}

static bool skin(ek_t *e, const ek_ui_draw_item_t *it, void *user) {
  (void)user;
  ek_rect_t r = it->rect;
  f32 lit = EK_MAX(it->hot, it->nav_focus ? 1.0f : 0.0f);
  f32 dim = it->disabled ? 0.35f : 1.0f;
  switch (it->kind) {
    case EK_UI_KIND_BUTTON: {
      glow(e, r, lit, GOLD);
      f32 s = r.height * 0.35f, push = it->active * 3.0f;
      ek_vec2_t q[4] = { { r.x + s, r.y + push }, { r.x + r.width, r.y + push }, { r.x + r.width - s, r.y + r.height + push }, { r.x, r.y + r.height + push } };
      ek_color_t a = { 70, 40, 120, (u8)(230 * dim) }, b = { 150, 60, 140, (u8)(230 * dim) };
      ek_draw_polygon_pro(e, q, 4, &(ek_shape_style_t){ .color = a, .color2 = b, .gradient = EK_GRADIENT_LINEAR, .angle = 20 });
      ek_draw_polygon_pro(e, q, 4, &(ek_shape_style_t){ .color = fade(GOLD, (0.35f + 0.65f * lit) * dim), .outline = 1.5f + lit });
      // An underline that grows when lit.
      f32 w = (r.width - s * 2.0f) * lit;
      if (lit > 0.05f) ek_draw_rect(e, (ek_rect_t){ r.x + r.width * 0.5f - w * 0.5f, r.y + r.height + 5, w, 2 }, GOLD);
      return true;
    }
    case EK_UI_KIND_CHECKBOX: // the mark box (the row is CHECKBOX too: only the small one is square)
      if (r.width > r.height * 2.0f) {
        glow(e, r, lit * 0.6f, GOLD);
        return true; // the row: just the glow
      } else {
        ek_vec2_t c = { r.x + r.width * 0.5f, r.y + r.height * 0.5f };
        f32 h = r.width * 0.55f;
        ek_vec2_t d[4] = { { c.x, c.y - h }, { c.x + h, c.y }, { c.x, c.y + h }, { c.x - h, c.y } };
        ek_draw_polygon_pro(e, d, 4, &(ek_shape_style_t){ .color = GOLD, .outline = 1.5f });
        if (it->desc->icon_t > 0.01f) {
          f32 k = it->desc->icon_t * 0.6f;
          ek_vec2_t f[4] = { { c.x, c.y - h * k }, { c.x + h * k, c.y }, { c.x, c.y + h * k }, { c.x - h * k, c.y } };
          ek_draw_polygon(e, f, 4, GOLD);
        }
        return true;
      }
    case EK_UI_KIND_SLIDER:
      glow(e, r, lit * 0.6f, GOLD);
      return true;
    case EK_UI_KIND_SLIDER_TRACK:
      return true; // the fill draws the segments
    case EK_UI_KIND_SLIDER_FILL: {
      // Ten segments along the track (the fill's parent), lit up to the value.
      ek_rect_t track = { r.x, r.y - 6, 0, r.height + 12 };
      const ek_ui_box_desc_t *d = it->desc;
      f32 full = d->width.kind == EK_UI_SIZE_PERCENT && d->width.value > 0.0f ? r.width / d->width.value : r.width;
      track.width = full;
      for (u32 i = 0; i < 10; i++) {
        f32 x0 = track.x + full * (f32)i / 10.0f, w = full / 10.0f - 3.0f;
        bool on = (f32)i < d->width.value * 10.0f - 0.01f;
        ek_draw_rect_pro(e, (ek_rect_t){ x0, track.y, w, track.height }, &(ek_shape_style_t){
          .color = on ? GOLD : (ek_color_t){ 80, 60, 110, 255 }, .radius = 1 });
      }
      return true;
    }
    case EK_UI_KIND_SLIDER_KNOB:
      return true; // segments need no knob
    case EK_UI_KIND_WINDOW:
    case EK_UI_KIND_PANEL: {
      f32 c = 18.0f;
      ek_vec2_t q[6] = { { r.x + c, r.y }, { r.x + r.width, r.y }, { r.x + r.width, r.y + r.height - c },
                         { r.x + r.width - c, r.y + r.height }, { r.x, r.y + r.height }, { r.x, r.y + c } };
      ek_draw_polygon(e, q, 6, (ek_color_t){ INK.r, INK.g, INK.b, 235 });
      ek_draw_polygon_pro(e, q, 6, &(ek_shape_style_t){ .color = (ek_color_t){ GOLD.r, GOLD.g, GOLD.b, 140 }, .outline = 1.5f });
      return true;
    }
    case EK_UI_KIND_TAB: {
      // Inside its own rect: the tab bar clips (it scrolls when tabs overflow), so nothing may spill out.
      if (lit > 0.01f) {
        ek_draw_rect_pro(e, r, &(ek_shape_style_t){ .color = fade(GOLD, 0.0f), .color2 = fade(GOLD, 0.22f * lit),
                                                     .gradient = EK_GRADIENT_LINEAR, .angle = 90, .radii = { 6, 6, 0, 0 } });
      }
      // The underline: full when selected, growing from the middle when lit.
      f32 u = it->selected ? 1.0f : 0.6f * lit;
      f32 w = (r.width - 16.0f) * u;
      if (u > 0.05f) ek_draw_rect(e, (ek_rect_t){ r.x + r.width * 0.5f - w * 0.5f, r.y + r.height - 3, w, 3 }, fade(GOLD, it->selected ? 1.0f : lit));
      return true;
    }
    case EK_UI_KIND_TAB_LINE:
      return true; // the tab draws its own underline
    case EK_UI_KIND_TAB_BAR:
      ek_draw_rect(e, (ek_rect_t){ r.x, r.y + r.height - 1, r.width, 1 }, (ek_color_t){ GOLD.r, GOLD.g, GOLD.b, 90 });
      return true;
    default:
      return false;
  }
}

static ek_ui_theme_t game_theme(ek_t *e) {
  ek_ui_theme_t t = ek_ui_theme_dark();
  t.font = ek_font_builtin(e, EK_FONT_SANS_BOLD);
  t.font_size = 22;
  t.text = (ek_color_t){ 250, 236, 214, 255 };
  t.text_weak = (ek_color_t){ 190, 160, 200, 255 };
  t.accent = GOLD;
  t.accent_text = INK;
  t.focus_border = GOLD;
  t.focus_overlay = (ek_color_t){ 0, 0, 0, 0 }; // the skin glows instead
  t.background = INK;
  t.background_alt = (ek_color_t){ 34, 24, 58, 255 };
  t.background_pop = (ek_color_t){ 60, 40, 96, 255 };
  t.field = (ek_color_t){ 30, 20, 50, 255 };
  t.button = (ek_color_t){ 70, 40, 120, 255 };
  t.border = (ek_color_t){ 120, 90, 150, 255 };
  t.floating_background = (ek_color_t){ 26, 18, 44, 250 };
  t.floating_border = (ek_color_t){ GOLD.r, GOLD.g, GOLD.b, 120 };
  t.radius = 0;
  t.window_radius = 0;
  t.padding = 14;
  t.gap = 14;
  t.row_height = 44;
  t.animation = 30; // calmer than a tool's 60
  t.skin = skin;
  return t;
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 17 game ui", .width = 1280, .height = 720, .resizable = true })) return NULL;
  game_t *g = EK_PUSH(ek_arena(e), game_t);
  g->vsync = g->subtitles = g->vibration = true;
  g->music = 0.7f;
  g->effects = 0.9f;
  g->voice = 0.8f;
  g->brightness = 0.5f;
  g->sensitivity = 0.4f;
  g->difficulty = 1;
  EK_MEM_COPY(g->name, "Player One", 11);
  return g;
}

static void background(ek_t *e, f32 t, f32 w, f32 h) {
  ek_draw_rect_pro(e, (ek_rect_t){ 0, 0, w, h }, &(ek_shape_style_t){
    .color = (ek_color_t){ 40, 16, 70, 255 }, .color2 = (ek_color_t){ 10, 8, 24, 255 }, .gradient = EK_GRADIENT_LINEAR, .angle = 90 });
  for (u32 i = 0; i < 60; i++) {
    f32 x = ek_fmodf((f32)i * 211.7f + t * (8.0f + (f32)(i % 5) * 6.0f), w), y = ek_fmodf((f32)i * 97.3f, h * 0.7f);
    f32 tw = 0.5f + 0.5f * ek_sinf(t * 2.0f + (f32)i);
    ek_draw_circle(e, (ek_vec2_t){ x, y }, 1.0f + (f32)(i % 3), (ek_color_t){ 255, 230, 200, (u8)(60 + 120 * tw) });
  }
  // Hills.
  for (u32 k = 0; k < 2; k++) {
    ek_vec2_t pts[34];
    for (u32 i = 0; i <= 32; i++) {
      f32 x = w * (f32)i / 32.0f;
      pts[i] = (ek_vec2_t){ x, h * (0.72f + 0.08f * (f32)k) + 30.0f * ek_sinf(x * 0.006f + (f32)k * 2.0f + t * 0.1f) };
    }
    pts[33] = (ek_vec2_t){ w, h };
    ek_vec2_t poly[35];
    EK_MEM_COPY(poly, pts, sizeof(pts));
    poly[34] = (ek_vec2_t){ 0, h };
    ek_draw_polygon(e, poly, 35, k ? (ek_color_t){ 22, 12, 40, 255 } : (ek_color_t){ 34, 18, 60, 255 });
  }
}

// A column of menu buttons in the middle of the screen.
static ek_ui_signal_t menu_button(ek_ui_t *ui, const char *label) {
  ek_ui_signal_t s;
  EK_UI_BOX(ui, "", .width = EK_UI_FIXED(320)) {
    s = ek_ui_button(ui, sp_cstr_as_str(label));
    ek_ui_box_desc(s.box)->width = EK_UI_GROW();
  }
  return s;
}

void ek_game_frame(ek_t *e, void *state) {
  game_t *g = state;
  g->t += ek_frame_dt(e);
  ek_draw_begin(e);
  ek_ui_t *ui = ek_ui(e);
  ek_ui_theme_t theme = game_theme(e);
  ek_ui_set_theme(ui, &theme);
  ek_window_t win = ek_window(e);
  background(e, g->t, (f32)win.width, (f32)win.height);
  bool back = (ek_key_pressed(e, EK_KEY_ESCAPE) || ek_pad_pressed(e, EK_PAD_ANY, EK_PAD_EAST)) && !ek_ui_cancel_used(ui);
  if (g->screen != g->shown) {
    g->shown = g->screen;
    g->focus_set = false; // a new screen: the focus goes to its first button
  }
  EK_UI_BOX(ui, "screen", .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN,
            .align_x = EK_UI_ALIGN_CENTER, .align_y = EK_UI_ALIGN_CENTER, .gap = 18) {
    ek_ui_text_box(ui, (sp_str_t){0}, sp_str_lit("STARFALL"), &(ek_ui_text_style_t){ .size = 72, .color = GOLD }, NULL);
    if (g->screen == SCREEN_MAIN) {
      ek_ui_text_box(ui, (sp_str_t){0}, sp_str_lit("a demo of a game menu, drawn by the game's own skin"),
                     &(ek_ui_text_style_t){ .size = 18, .color = theme.text_weak }, NULL);
      ek_ui_space(ui, 10);
      ek_ui_signal_t play = menu_button(ui, "Play");
      if (!g->focus_set) {
        ek_ui_set_focus(ui, play.box);
        g->focus_set = true;
      }
      if (play.clicked) g->presses++;
      EK_UI_DISABLED_IF(ui, true) menu_button(ui, "Continue");
      if (menu_button(ui, "Settings").clicked) g->screen = SCREEN_SETTINGS;
      if (menu_button(ui, "Credits").clicked) g->screen = SCREEN_CREDITS;
      if (menu_button(ui, "Quit").clicked) ek_quit(e);
    } else if (g->screen == SCREEN_SETTINGS) {
      EK_UI_BOX(ui, "settings", .width = EK_UI_FIXED(620), .direction = EK_UI_COLUMN, .padding = EK_UI_PAD(26), .gap = 14,
                .kind = EK_UI_KIND_PANEL) {
        ek_ui_tab_bar_begin(ui, sp_str_lit("tabs"));
        // Forms: labels in one column, controls lined up after it.
        if (ek_ui_tab(ui, sp_str_lit("Video"), NULL)) {
          EK_UI_FORM(ui, "video") {
            EK_UI_FORM_ROW(ui, "Fullscreen") ek_ui_toggle(ui, sp_str_lit("##fullscreen"), &g->fullscreen);
            EK_UI_FORM_ROW(ui, "Vsync") ek_ui_checkbox(ui, sp_str_lit("##vsync"), &g->vsync);
            const char *res[] = { "1280 x 720", "1920 x 1080", "2560 x 1440", "3840 x 2160" };
            ek_ui_dropdown(ui, sp_str_lit("Resolution"), res, 4, &g->resolution);
            ek_ui_slider(ui, sp_str_lit("Brightness"), &g->brightness, 0, 1);
          }
          ek_ui_tab_end(ui);
        }
        if (ek_ui_tab(ui, sp_str_lit("Audio"), NULL)) {
          EK_UI_FORM(ui, "audio") {
            ek_ui_slider(ui, sp_str_lit("Music"), &g->music, 0, 1);
            ek_ui_slider(ui, sp_str_lit("Effects"), &g->effects, 0, 1);
            ek_ui_slider(ui, sp_str_lit("Voices"), &g->voice, 0, 1);
            EK_UI_FORM_ROW(ui, "Subtitles") ek_ui_checkbox(ui, sp_str_lit("##subtitles"), &g->subtitles);
          }
          ek_ui_tab_end(ui);
        }
        if (ek_ui_tab(ui, sp_str_lit("Controls"), NULL)) {
          EK_UI_FORM(ui, "controls") {
            ek_ui_slider(ui, sp_str_lit("Sensitivity"), &g->sensitivity, 0, 1);
            EK_UI_FORM_ROW(ui, "Invert Y") ek_ui_checkbox(ui, sp_str_lit("##invert"), &g->invert);
            EK_UI_FORM_ROW(ui, "Vibration") ek_ui_checkbox(ui, sp_str_lit("##vibration"), &g->vibration);
            EK_UI_FORM_ROW(ui, "Difficulty") {
              ek_ui_radio(ui, sp_str_lit("Easy"), &g->difficulty, 0);
              ek_ui_radio(ui, sp_str_lit("Normal"), &g->difficulty, 1);
              ek_ui_radio(ui, sp_str_lit("Hard"), &g->difficulty, 2);
            }
          }
          ek_ui_tab_end(ui);
        }
        // A text field: started from the pad (south on it), the on-screen keyboard types into it.
        if (ek_ui_tab(ui, sp_str_lit("Profile"), NULL)) {
          EK_UI_FORM(ui, "profile") {
            ek_ui_text_field(ui, sp_str_lit("Name##name"), g->name, sizeof(g->name));
          }
          ek_ui_tab_end(ui);
        }
        ek_ui_tab_bar_end(ui);
        ek_ui_signal_t done = menu_button(ui, "Back");
        if (!g->focus_set) {
          ek_ui_set_focus(ui, done.box);
          g->focus_set = true;
        }
        if (done.clicked || back) g->screen = SCREEN_MAIN;
      }
    } else {
      EK_UI_BOX(ui, "credits", .width = EK_UI_FIXED(560), .direction = EK_UI_COLUMN, .padding = EK_UI_PAD(26), .gap = 10,
                .align_x = EK_UI_ALIGN_CENTER, .kind = EK_UI_KIND_PANEL) {
        ek_ui_text_box(ui, (sp_str_t){0}, sp_str_lit("Made with ek. The menu you are looking at is the same UI as sample "
                                                      "16's editor: one framework, a theme and a skin function apart."),
                       &(ek_ui_text_style_t){ .size = 18, .color = theme.text_weak, .align = EK_ALIGN_CENTER }, NULL);
        ek_ui_signal_t done = menu_button(ui, "Back");
        if (!g->focus_set) {
          ek_ui_set_focus(ui, done.box);
          g->focus_set = true;
        }
        if (done.clicked || back) g->screen = SCREEN_MAIN;
      }
    }
  }
  // The hints, bottom right.
  EK_UI_BOX(ui, "hints", .padding = EK_UI_PAD_XY(16, 8), .gap = 18, .align_y = EK_UI_ALIGN_CENTER,
            .floating = { .kind = EK_UI_FLOAT_SCREEN, .self = EK_UI_RIGHT_BOTTOM, .to = EK_UI_RIGHT_BOTTOM, .offset = { -20, -16 } }) {
    const char *hints[] = { ek_ui_keyboard_open(ui) ? "(X) delete" : "(A) select", "(B) back", "LB / RB tabs" };
    for (u32 i = 0; i < 3; i++) {
      ek_ui_text_box(ui, (sp_str_t){0}, sp_cstr_as_str(hints[i]), &(ek_ui_text_style_t){ .size = 16, .color = theme.text_weak }, NULL);
    }
  }
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
