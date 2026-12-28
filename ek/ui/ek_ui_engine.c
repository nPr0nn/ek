// ek.h's UI: the engine's ek_ui_t over the pure core. It begins at the first
// ek_ui call in a frame (input from the snapshot: the mouse at window pixels,
// keys and gamepads turned into navigation, typed text, the clipboard when
// pasting), and ek_draw_end lays it out and draws it over everything in a
// .screen view: each box through the theme's skin, or the default look
// (flat fills, 1-pixel borders, a lift and a glow when hot,
// sunk in when pressed, a blue ring for the keyboard focus), with vector
// shapes, icons drawn as shapes, images, SVGs and text. Unity fragment after
// the API files.

// ---------------------------------------------------------------------------
// Text metrics through the text module (left-to-right text: carets in
// right-to-left runs land at their logical place, not their visual one).

static bool ek_ui_engine_layout(ek_t *e, sp_str_t text, ek_font_t font, f32 size, f32 wrap, ek_arena_t *arena,
                            ek_text_resolved_t *st, ek_shaped_t *shaped, ek_layout_t *lay) {
  if (!ek_text_resolve(e, &(ek_text_style_t){ .font = font, .size = size, .wrap = wrap }, st)) return false;
  if (!ek_text_shape(e->text, st->font, text, EK_TEXT_DIR_LTR, shaped)) return false;
  ek_text_layout(e->text, shaped, &st->layout, arena, lay);
  return true;
}

static ek_vec2_t ek_ui_engine_measure(void *user, sp_str_t text, ek_font_t font, f32 size, f32 wrap) {
  return ek_measure_text((ek_t *)user, text, &(ek_text_style_t){ .font = font, .size = size, .wrap = wrap });
}

static f32 ek_ui_engine_line_height(void *user, ek_font_t font, f32 size) {
  ek_t *e = user;
  if (font.v == EK_FONT_PIXEL_HANDLE) return ek_text_pixel_grid(size, 0.0f).line; // a bitmap font: no shaping
  ek_text_resolved_t st;
  if (!e->text || !ek_text_resolve(e, &(ek_text_style_t){ .font = font, .size = size }, &st)) return size * 1.3f;
  return st.layout.line_height * st.size;
}

// The pen before byte index on line li: the advances of the line's glyphs before it.
static f32 ek_ui_engine_pen(const ek_shaped_t *shaped, const ek_text_line_t *line, u32 index, f32 spacing) {
  f32 x = line->x;
  for (u32 g = 0; g < shaped->glyph_count; g++) {
    const ek_shaped_glyph_t *sg = &shaped->glyphs[g];
    if (sg->cluster >= line->text_start && sg->cluster < index) x += sg->advance + spacing;
  }
  return x;
}

static ek_vec2_t ek_ui_engine_caret(void *user, sp_str_t text, ek_font_t font, f32 size, f32 wrap, u32 index) {
  ek_t *e = user;
  if (font.v == EK_FONT_PIXEL_HANDLE) return ek_text_pixel_caret(text, size, wrap, index); // the shaper doesn't know it
  if (!e->text || !text.len) return (ek_vec2_t){0};
  ek_temp_t scratch = ek_scratch_begin(NULL);
  ek_text_resolved_t st;
  ek_shaped_t shaped;
  ek_layout_t lay;
  ek_vec2_t out = {0};
  if (ek_ui_engine_layout(e, text, font, size, wrap, scratch.arena, &st, &shaped, &lay) && lay.line_count) {
    f32 lh = st.layout.line_height;
    u32 li = lay.line_count - 1u;
    for (u32 i = 0; i < lay.line_count; i++) {
      if (index >= lay.lines[i].text_start && index < lay.lines[i].text_end) {
        li = i;
        break;
      }
    }
    const ek_text_line_t *line = &lay.lines[li];
    if (index == text.len && text.data[text.len - 1u] == '\n' && line->text_start < text.len) {
      out = (ek_vec2_t){ 0.0f, (f32)lay.line_count * lh * st.size }; // after a final newline: an empty line
    } else {
      out = (ek_vec2_t){ ek_ui_engine_pen(&shaped, line, index, st.layout.spacing) * st.size, (f32)li * lh * st.size };
    }
  }
  ek_temp_end(scratch);
  return out;
}

static u32 ek_ui_engine_hit(void *user, sp_str_t text, ek_font_t font, f32 size, f32 wrap, ek_vec2_t p) {
  ek_t *e = user;
  if (font.v == EK_FONT_PIXEL_HANDLE) return ek_text_pixel_hit(text, size, wrap, p);
  if (!e->text || !text.len) return 0;
  ek_temp_t scratch = ek_scratch_begin(NULL);
  ek_text_resolved_t st;
  ek_shaped_t shaped;
  ek_layout_t lay;
  u32 best = 0;
  if (ek_ui_engine_layout(e, text, font, size, wrap, scratch.arena, &st, &shaped, &lay) && lay.line_count) {
    f32 lh = st.layout.line_height * st.size;
    s32 li = (s32)ek_floorf(p.y / EK_MAX(lh, 1e-3f));
    bool past_end = li >= (s32)lay.line_count && text.data[text.len - 1u] == '\n';
    li = EK_CLAMP(li, 0, (s32)lay.line_count - 1);
    if (past_end) {
      best = text.len;
    } else {
      const ek_text_line_t *line = &lay.lines[li];
      // Candidates: the line's glyph boundaries, before its newline.
      u32 end = line->text_end;
      if (end > line->text_start && text.data[end - 1u] == '\n') end--;
      f32 best_d = 1e30f;
      for (u32 i = line->text_start;; ) {
        f32 x = ek_ui_engine_pen(&shaped, line, i, st.layout.spacing) * st.size;
        f32 d = ek_absf(x - p.x);
        if (d < best_d) {
          best_d = d;
          best = i;
        }
        if (i >= end) break;
        // The next cluster start after i.
        u32 next = end;
        for (u32 g = 0; g < shaped.glyph_count; g++) {
          u32 c = shaped.glyphs[g].cluster;
          if (c > i && c < next) next = c;
        }
        i = next;
      }
    }
  }
  ek_temp_end(scratch);
  return best;
}

// ---------------------------------------------------------------------------
// Input

static u32 ek_ui_engine_keys(ek_t *e) {
  u32 keys = 0;
  const struct { ek_key_t key; u32 bit; } repeat[] = {
    { EK_KEY_LEFT, EK_UI_KEY_LEFT }, { EK_KEY_RIGHT, EK_UI_KEY_RIGHT }, { EK_KEY_UP, EK_UI_KEY_UP },
    { EK_KEY_DOWN, EK_UI_KEY_DOWN }, { EK_KEY_HOME, EK_UI_KEY_HOME }, { EK_KEY_END, EK_UI_KEY_END },
    { EK_KEY_BACKSPACE, EK_UI_KEY_BACKSPACE }, { EK_KEY_DELETE, EK_UI_KEY_DELETE },
    { EK_KEY_PAGE_UP, EK_UI_KEY_PAGE_UP }, { EK_KEY_PAGE_DOWN, EK_UI_KEY_PAGE_DOWN },
    { EK_KEY_ENTER, EK_UI_KEY_ENTER }, { EK_KEY_KP_ENTER, EK_UI_KEY_ENTER },
  };
  for (u32 i = 0; i < EK_ARRAY_COUNT(repeat); i++) {
    if (ek_key_repeated(e, repeat[i].key)) keys |= repeat[i].bit;
  }
  if (ek_key_pressed(e, EK_KEY_TAB)) keys |= EK_UI_KEY_TAB;
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) keys |= EK_UI_KEY_ESCAPE;
  u32 mods = ek_mods(e);
  if (mods & (EK_MOD_CTRL | EK_MOD_SUPER)) {
    if (ek_key_pressed(e, EK_KEY_A)) keys |= EK_UI_KEY_SELECT_ALL;
    if (ek_key_pressed(e, EK_KEY_C)) keys |= EK_UI_KEY_COPY;
    if (ek_key_pressed(e, EK_KEY_V)) keys |= EK_UI_KEY_PASTE;
    if (ek_key_pressed(e, EK_KEY_X)) keys |= EK_UI_KEY_CUT;
    if (ek_key_repeated(e, EK_KEY_Z)) keys |= (mods & EK_MOD_SHIFT) ? EK_UI_KEY_REDO : EK_UI_KEY_UNDO;
    if (ek_key_repeated(e, EK_KEY_Y)) keys |= EK_UI_KEY_REDO;
  }
  return keys;
}

// Navigation from the keyboard (arrows only once the ring shows: Tab shows
// it) and the gamepads (the d-pad and left stick, with repeats).
#define EK_UI_PAD_FIRST_REPEAT 0.35f
#define EK_UI_PAD_REPEAT 0.09f

static u32 ek_ui_engine_nav(ek_t *e, ek_ui_t *ui, bool *from_pad) {
  u32 nav = 0;
  u32 mods = ek_mods(e);
  bool keyboard = !ui->nav_keyboard_off;
  bool ring = (keyboard && ui->nav_visible) || ui->popup_count || ui->nav_keys_on;
  if (keyboard && ek_key_pressed(e, EK_KEY_TAB)) nav |= (mods & EK_MOD_CTRL) ? ((mods & EK_MOD_SHIFT) ? EK_UI_NAV_TAB_PREV : EK_UI_NAV_TAB_NEXT)
                                                                  : ((mods & EK_MOD_SHIFT) ? EK_UI_NAV_PREV : EK_UI_NAV_NEXT);
  if (ring) {
    if (ek_key_repeated(e, EK_KEY_UP)) nav |= EK_UI_NAV_UP;
    if (ek_key_repeated(e, EK_KEY_DOWN)) nav |= EK_UI_NAV_DOWN;
    if (ek_key_repeated(e, EK_KEY_LEFT)) nav |= EK_UI_NAV_LEFT;
    if (ek_key_repeated(e, EK_KEY_RIGHT)) nav |= EK_UI_NAV_RIGHT;
    if (ek_key_pressed(e, EK_KEY_ENTER) || ek_key_pressed(e, EK_KEY_KP_ENTER) || ek_key_pressed(e, EK_KEY_SPACE)) nav |= EK_UI_NAV_ACTIVATE;
  }
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) nav |= EK_UI_NAV_CANCEL;
  if (ek_key_pressed(e, EK_KEY_MENU)) nav |= EK_UI_NAV_MENU;
  *from_pad = false;
  // Gamepads: any pad drives it.
  ek_vec2_t stick = ek_pad_stick(e, EK_PAD_ANY, EK_PAD_STICK_LEFT);
  u32 dir = 0;
  if (ek_pad_down(e, EK_PAD_ANY, EK_PAD_DPAD_UP) || stick.y < -0.5f) dir |= EK_UI_NAV_UP;
  if (ek_pad_down(e, EK_PAD_ANY, EK_PAD_DPAD_DOWN) || stick.y > 0.5f) dir |= EK_UI_NAV_DOWN;
  if (ek_pad_down(e, EK_PAD_ANY, EK_PAD_DPAD_LEFT) || stick.x < -0.5f) dir |= EK_UI_NAV_LEFT;
  if (ek_pad_down(e, EK_PAD_ANY, EK_PAD_DPAD_RIGHT) || stick.x > 0.5f) dir |= EK_UI_NAV_RIGHT;
  if (!ui->nav_gamepad_on) { // what is held when a screen comes was meant for the game: let go first
    e->ui_pad_dir = dir;
    e->ui_pad_repeat = 1e9f;
    return nav;
  }
  u32 pad = 0;
  if (ek_pad_pressed(e, EK_PAD_ANY, EK_PAD_SOUTH)) pad |= EK_UI_NAV_ACTIVATE;
  if (ek_pad_pressed(e, EK_PAD_ANY, EK_PAD_EAST)) pad |= EK_UI_NAV_CANCEL;
  if (ek_pad_pressed(e, EK_PAD_ANY, EK_PAD_WEST)) pad |= EK_UI_NAV_MENU;
  if (ek_pad_pressed(e, EK_PAD_ANY, EK_PAD_LEFT_SHOULDER)) pad |= EK_UI_NAV_TAB_PREV;
  if (ek_pad_pressed(e, EK_PAD_ANY, EK_PAD_RIGHT_SHOULDER)) pad |= EK_UI_NAV_TAB_NEXT;
  if (dir != e->ui_pad_dir) { // a new direction moves now
    e->ui_pad_dir = dir;
    e->ui_pad_repeat = EK_UI_PAD_FIRST_REPEAT;
    pad |= dir;
  } else if (dir) {
    e->ui_pad_repeat -= ek_frame_dt(e);
    if (e->ui_pad_repeat <= 0.0f) {
      e->ui_pad_repeat += EK_UI_PAD_REPEAT;
      pad |= dir;
    }
  }
  if (pad) *from_pad = true;
  return nav | pad;
}

ek_ui_t *ek_ui(ek_t *e) {
  EK_ASSERT(ek_lane_idx() == 0 && e->drawing && "ek_ui: lane 0, between ek_draw_begin and ek_draw_end");
  if (!e->ui) {
    ek_ui_host_t host = { .measure = ek_ui_engine_measure, .caret = ek_ui_engine_caret, .hit = ek_ui_engine_hit,
                          .line_height = ek_ui_engine_line_height, .user = e };
    e->ui = ek_ui_create(e->arena, &host);
    ek_ui_theme_t theme = ek_ui_theme_dark();
    ek_ui_set_theme(e->ui, &theme);
  }
  // Themes made from ek_ui_theme_dark() and friends name no fonts: the built-in ones.
  if (!e->ui->base.mono_font.v) e->ui->base.mono_font = ek_font_builtin(e, EK_FONT_MONO);
  if (!e->ui->base.bold_font.v) e->ui->base.bold_font = ek_font_builtin(e, EK_FONT_SANS_BOLD);
  if (e->ui_frame != e->frame_index + 1u) {
    e->ui_frame = e->frame_index + 1u;
    ek_window_t w = ek_window(e);
    ek_vec2_t delta = ek_mouse_delta(e);
    ek_ui_input_t in = {
      .mouse = ek_mouse_screen(e),
      .mouse_moved = delta.x != 0.0f || delta.y != 0.0f,
      .wheel = ek_mouse_wheel(e),
      .text = ek_text_input(e),
      .mods = ek_mods(e),
      .keys = ek_ui_engine_keys(e),
      .dt = ek_frame_dt(e),
      .size = { (f32)w.width, (f32)w.height },
      .scale = w.scale,
    };
    in.nav = ek_ui_engine_nav(e, e->ui, &in.nav_gamepad);
    for (u32 b = 0; b < 3; b++) {
      in.mouse_down[b] = ek_mouse_down(e, (ek_mouse_button_t)b);
      in.mouse_pressed[b] = ek_mouse_pressed(e, (ek_mouse_button_t)b);
      in.mouse_released[b] = ek_mouse_released(e, (ek_mouse_button_t)b);
    }
    ek_ui_frame_begin(e->ui, &in);
    // After the begin: it clears the frame arena the pasted text is copied into.
    if ((in.keys & EK_UI_KEY_PASTE) && e->platform) {
      ek_temp_t scratch = ek_scratch_begin(NULL);
      ek_ui_set_clipboard_in(e->ui, ek_clipboard_get(e, scratch.arena));
      ek_temp_end(scratch);
    }
  }
  return e->ui;
}

// ---------------------------------------------------------------------------
// Icons: shapes in a unit square about the box's centre (crisp at any size).

typedef struct {
  ek_t *e;
  f32 cx, cy, s, w; // centre, size, stroke width
  ek_color_t c;
} ek_ui_pen_t;

static ek_vec2_t ek_ui_p(const ek_ui_pen_t *p, f32 x, f32 y) {
  return (ek_vec2_t){ p->cx + x * p->s, p->cy + y * p->s };
}

static void ek_ui_line(const ek_ui_pen_t *p, f32 x0, f32 y0, f32 x1, f32 y1) {
  ek_draw_line(p->e, ek_ui_p(p, x0, y0), ek_ui_p(p, x1, y1), p->w, p->c);
}

static void ek_ui_poly(const ek_ui_pen_t *p, const f32 *xy, u32 n, bool closed, bool fill) {
  ek_vec2_t pts[16];
  n = EK_MIN(n, 16u);
  for (u32 i = 0; i < n; i++) pts[i] = ek_ui_p(p, xy[i * 2u], xy[i * 2u + 1u]);
  if (fill) ek_draw_polygon(p->e, pts, n, p->c);
  else ek_draw_lines_pro(p->e, pts, n, p->w, closed, &(ek_shape_style_t){ .color = p->c, .join = EK_JOIN_ROUND });
}

static void ek_ui_engine_icon(ek_t *e, ek_rect_t r, ek_ui_icon_t icon, f32 t, ek_color_t c) {
  f32 s = EK_MIN(r.width, r.height);
  ek_ui_pen_t p = { e, r.x + r.width * 0.5f, r.y + r.height * 0.5f, s, EK_MAX(s * 0.11f, 1.3f), c };
  switch (icon) {
    case EK_UI_ICON_CHECK: {
      if (t <= 0.01f) break;
      // The stroke drawn up to t of its length: down the short leg, then up the long one.
      ek_vec2_t a = ek_ui_p(&p, -0.27f, 0.02f), b = ek_ui_p(&p, -0.08f, 0.22f), c3 = ek_ui_p(&p, 0.28f, -0.2f);
      f32 l0 = 0.27f, l1 = 0.54f, at = t * (l0 + l1);
      ek_vec2_t pts[3] = { a, b, c3 };
      u32 n = 3;
      if (at < l0) {
        pts[1] = ek_lerp2(a, b, at / l0);
        n = 2;
      } else {
        pts[2] = ek_lerp2(b, c3, (at - l0) / l1);
      }
      ek_draw_lines_pro(e, pts, n, EK_MAX(s * 0.13f, 1.5f), false, &(ek_shape_style_t){ .color = c });
      break;
    }
    case EK_UI_ICON_DOT:
      if (t > 0.01f) ek_draw_circle(e, (ek_vec2_t){ p.cx, p.cy }, s * 0.5f * t, c);
      break;
    case EK_UI_ICON_CHEVRON: {
      f32 a = t * 90.0f * (EK_PI / 180.0f), cs = ek_cosf(a), sn = ek_sinf(a);
      const f32 local[3][2] = { { -0.14f, -0.3f }, { 0.16f, 0.0f }, { -0.14f, 0.3f } };
      ek_vec2_t pts[3];
      for (u32 i = 0; i < 3; i++) {
        f32 x = local[i][0] * s, y = local[i][1] * s;
        pts[i] = (ek_vec2_t){ p.cx + cs * x - sn * y, p.cy + sn * x + cs * y };
      }
      ek_draw_lines_pro(e, pts, 3, EK_MAX(s * 0.14f, 1.4f), false, &(ek_shape_style_t){ .color = c });
      break;
    }
    case EK_UI_ICON_CLOSE: ek_ui_line(&p, -0.25f, -0.25f, 0.25f, 0.25f); ek_ui_line(&p, 0.25f, -0.25f, -0.25f, 0.25f); break;
    case EK_UI_ICON_PLUS: ek_ui_line(&p, -0.3f, 0, 0.3f, 0); ek_ui_line(&p, 0, -0.3f, 0, 0.3f); break;
    case EK_UI_ICON_MINUS: ek_ui_line(&p, -0.3f, 0, 0.3f, 0); break;
    case EK_UI_ICON_MENU: ek_ui_line(&p, -0.32f, -0.25f, 0.32f, -0.25f); ek_ui_line(&p, -0.32f, 0, 0.32f, 0); ek_ui_line(&p, -0.32f, 0.25f, 0.32f, 0.25f); break;
    case EK_UI_ICON_SEARCH:
      ek_draw_ring(e, ek_ui_p(&p, -0.08f, -0.08f), s * 0.24f - p.w * 0.5f, s * 0.24f + p.w * 0.5f, 0, 360, c);
      ek_ui_line(&p, 0.1f, 0.1f, 0.34f, 0.34f);
      break;
    case EK_UI_ICON_FOLDER: {
      const f32 xy[] = { -0.4f, -0.28f, -0.1f, -0.28f, 0.0f, -0.18f, 0.4f, -0.18f, 0.4f, 0.3f, -0.4f, 0.3f };
      ek_ui_poly(&p, xy, 6, true, t > 0.5f);
      break;
    }
    case EK_UI_ICON_FILE: {
      const f32 xy[] = { -0.3f, -0.4f, 0.12f, -0.4f, 0.3f, -0.22f, 0.3f, 0.4f, -0.3f, 0.4f };
      ek_ui_poly(&p, xy, 5, true, false);
      ek_ui_line(&p, -0.15f, 0.0f, 0.15f, 0.0f);
      ek_ui_line(&p, -0.15f, 0.18f, 0.15f, 0.18f);
      break;
    }
    case EK_UI_ICON_PLAY: {
      const f32 xy[] = { -0.25f, -0.32f, 0.32f, 0.0f, -0.25f, 0.32f };
      ek_ui_poly(&p, xy, 3, true, true);
      break;
    }
    case EK_UI_ICON_PAUSE:
      ek_draw_rect(e, (ek_rect_t){ p.cx - s * 0.25f, p.cy - s * 0.3f, s * 0.17f, s * 0.6f }, c);
      ek_draw_rect(e, (ek_rect_t){ p.cx + s * 0.08f, p.cy - s * 0.3f, s * 0.17f, s * 0.6f }, c);
      break;
    case EK_UI_ICON_STOP: ek_draw_rect_pro(e, (ek_rect_t){ p.cx - s * 0.27f, p.cy - s * 0.27f, s * 0.54f, s * 0.54f }, &(ek_shape_style_t){ .color = c, .radius = s * 0.06f }); break;
    case EK_UI_ICON_ARROW_UP: ek_draw_arrow(e, ek_ui_p(&p, 0, 0.32f), ek_ui_p(&p, 0, -0.32f), p.w, c); break;
    case EK_UI_ICON_ARROW_DOWN: ek_draw_arrow(e, ek_ui_p(&p, 0, -0.32f), ek_ui_p(&p, 0, 0.32f), p.w, c); break;
    case EK_UI_ICON_ARROW_LEFT: ek_draw_arrow(e, ek_ui_p(&p, 0.32f, 0), ek_ui_p(&p, -0.32f, 0), p.w, c); break;
    case EK_UI_ICON_ARROW_RIGHT: ek_draw_arrow(e, ek_ui_p(&p, -0.32f, 0), ek_ui_p(&p, 0.32f, 0), p.w, c); break;
    case EK_UI_ICON_GRIP:
      for (u32 i = 0; i < 3; i++) {
        f32 o = 0.35f - (f32)i * 0.22f;
        ek_ui_line(&p, o, 0.35f, 0.35f, o);
      }
      break;
    case EK_UI_ICON_GEAR:
      ek_draw_ngon_pro(e, (ek_vec2_t){ p.cx, p.cy }, 8, s * 0.42f, &(ek_shape_style_t){ .color = c, .outline = p.w, .rotation = 22.5f });
      ek_draw_ring(e, (ek_vec2_t){ p.cx, p.cy }, s * 0.1f, s * 0.1f + p.w, 0, 360, c);
      break;
    case EK_UI_ICON_STAR: {
      f32 xy[20];
      for (u32 i = 0; i < 10; i++) {
        f32 a = (f32)i * (EK_PI / 5.0f) - EK_PI * 0.5f, rad = (i & 1u) ? 0.18f : 0.42f;
        xy[i * 2u] = ek_cosf(a) * rad;
        xy[i * 2u + 1u] = ek_sinf(a) * rad + 0.04f;
      }
      ek_ui_poly(&p, xy, 10, true, t > 0.5f);
      break;
    }
    case EK_UI_ICON_HOME: {
      const f32 xy[] = { -0.38f, 0.0f, 0.0f, -0.36f, 0.38f, 0.0f };
      ek_ui_poly(&p, xy, 3, false, false);
      const f32 body[] = { -0.26f, -0.08f, -0.26f, 0.36f, 0.26f, 0.36f, 0.26f, -0.08f };
      ek_ui_poly(&p, body, 4, false, false);
      break;
    }
    case EK_UI_ICON_EYE:
      ek_draw_ellipse_pro(e, (ek_vec2_t){ p.cx, p.cy }, (ek_vec2_t){ s * 0.42f, s * 0.25f }, &(ek_shape_style_t){ .color = c, .outline = p.w });
      ek_draw_circle(e, (ek_vec2_t){ p.cx, p.cy }, s * 0.11f, c);
      break;
    case EK_UI_ICON_CUBE: {
      ek_draw_ngon_pro(e, (ek_vec2_t){ p.cx, p.cy }, 6, s * 0.42f, &(ek_shape_style_t){ .color = c, .outline = p.w, .join = EK_JOIN_ROUND });
      ek_ui_line(&p, 0, 0, 0, 0.42f);
      ek_ui_line(&p, 0, 0, -0.36f, -0.21f);
      ek_ui_line(&p, 0, 0, 0.36f, -0.21f);
      break;
    }
    case EK_UI_ICON_IMAGE: {
      ek_draw_rect_pro(e, (ek_rect_t){ p.cx - s * 0.38f, p.cy - s * 0.3f, s * 0.76f, s * 0.6f }, &(ek_shape_style_t){ .color = c, .outline = p.w, .radius = s * 0.06f });
      const f32 hills[] = { -0.3f, 0.22f, -0.08f, -0.02f, 0.06f, 0.12f, 0.16f, 0.04f, 0.3f, 0.22f };
      ek_ui_poly(&p, hills, 5, false, false);
      ek_draw_circle(e, ek_ui_p(&p, 0.16f, -0.13f), s * 0.06f, c);
      break;
    }
    case EK_UI_ICON_TEXT: ek_ui_line(&p, -0.3f, -0.3f, 0.3f, -0.3f); ek_ui_line(&p, 0, -0.3f, 0, 0.34f); break;
    case EK_UI_ICON_CONSOLE: {
      const f32 xy[] = { -0.34f, -0.2f, -0.12f, 0.0f, -0.34f, 0.2f };
      ek_ui_poly(&p, xy, 3, false, false);
      ek_ui_line(&p, 0.0f, 0.26f, 0.32f, 0.26f);
      break;
    }
    case EK_UI_ICON_SQUARE: ek_draw_rect_pro(e, (ek_rect_t){ p.cx - s * 0.3f, p.cy - s * 0.3f, s * 0.6f, s * 0.6f }, &(ek_shape_style_t){ .color = c, .outline = p.w, .radius = s * 0.05f }); break;
    case EK_UI_ICON_HEART:
      ek_draw_circle(e, ek_ui_p(&p, -0.15f, -0.1f), s * 0.19f, c);
      ek_draw_circle(e, ek_ui_p(&p, 0.15f, -0.1f), s * 0.19f, c);
      ek_draw_triangle(e, ek_ui_p(&p, -0.33f, -0.02f), ek_ui_p(&p, 0.33f, -0.02f), ek_ui_p(&p, 0.0f, 0.36f), c);
      break;
    case EK_UI_ICON_INFO:
      ek_draw_ring(e, (ek_vec2_t){ p.cx, p.cy }, s * 0.42f - p.w, s * 0.42f, 0, 360, c);
      ek_draw_circle(e, ek_ui_p(&p, 0, -0.18f), p.w * 0.8f, c);
      ek_ui_line(&p, 0, -0.02f, 0, 0.22f);
      break;
    case EK_UI_ICON_WARNING: {
      const f32 xy[] = { 0.0f, -0.38f, 0.4f, 0.34f, -0.4f, 0.34f };
      ek_ui_poly(&p, xy, 3, true, false);
      ek_ui_line(&p, 0, -0.12f, 0, 0.1f);
      ek_draw_circle(e, ek_ui_p(&p, 0, 0.22f), p.w * 0.7f, c);
      break;
    }
    case EK_UI_ICON_INBOX: {
      const f32 tray[] = { -0.38f, 0.02f, -0.24f, -0.3f, 0.24f, -0.3f, 0.38f, 0.02f, 0.38f, 0.32f, -0.38f, 0.32f };
      ek_ui_poly(&p, tray, 6, true, false);
      const f32 dip[] = { -0.38f, 0.02f, -0.13f, 0.02f, -0.07f, 0.13f, 0.07f, 0.13f, 0.13f, 0.02f, 0.38f, 0.02f };
      ek_ui_poly(&p, dip, 6, false, false);
      break;
    }
    case EK_UI_ICON_SEND: {
      const f32 xy[] = { -0.38f, -0.04f, 0.38f, -0.36f, 0.08f, 0.38f, -0.02f, 0.06f };
      ek_ui_poly(&p, xy, 4, true, false);
      ek_ui_line(&p, -0.02f, 0.06f, 0.38f, -0.36f);
      break;
    }
    case EK_UI_ICON_ARCHIVE: {
      ek_draw_rect_pro(e, (ek_rect_t){ p.cx - s * 0.38f, p.cy - s * 0.34f, s * 0.76f, s * 0.2f }, &(ek_shape_style_t){ .color = c, .outline = p.w, .radius = s * 0.04f });
      const f32 box[] = { -0.31f, -0.14f, -0.31f, 0.34f, 0.31f, 0.34f, 0.31f, -0.14f };
      ek_ui_poly(&p, box, 4, false, false);
      ek_ui_line(&p, -0.09f, 0.05f, 0.09f, 0.05f);
      break;
    }
    case EK_UI_ICON_TRASH: {
      ek_ui_line(&p, -0.36f, -0.24f, 0.36f, -0.24f);
      const f32 lid[] = { -0.1f, -0.24f, -0.1f, -0.35f, 0.1f, -0.35f, 0.1f, -0.24f };
      ek_ui_poly(&p, lid, 4, false, false);
      const f32 body[] = { -0.26f, -0.24f, -0.21f, 0.36f, 0.21f, 0.36f, 0.26f, -0.24f };
      ek_ui_poly(&p, body, 4, false, false);
      ek_ui_line(&p, -0.07f, -0.06f, -0.07f, 0.18f);
      ek_ui_line(&p, 0.07f, -0.06f, 0.07f, 0.18f);
      break;
    }
    case EK_UI_ICON_BELL: {
      const f32 xy[] = { -0.32f, 0.2f, -0.23f, 0.08f, -0.23f, -0.08f, -0.13f, -0.27f, 0.0f, -0.32f, 0.13f, -0.27f,
                         0.23f, -0.08f, 0.23f, 0.08f, 0.32f, 0.2f };
      ek_ui_poly(&p, xy, 9, true, false);
      ek_ui_line(&p, -0.08f, 0.33f, 0.08f, 0.33f);
      break;
    }
    case EK_UI_ICON_SUN:
      ek_draw_ring(e, (ek_vec2_t){ p.cx, p.cy }, s * 0.15f - p.w * 0.5f, s * 0.15f + p.w * 0.5f, 0, 360, c);
      for (u32 i = 0; i < 8; i++) {
        f32 a = (f32)i * (EK_PI / 4.0f), cs = ek_cosf(a), sn = ek_sinf(a);
        ek_ui_line(&p, cs * 0.27f, sn * 0.27f, cs * 0.38f, sn * 0.38f);
      }
      break;
    case EK_UI_ICON_MOON: {
      // A crescent: the outer circle's arc, then the inner one's back.
      f32 xy[32];
      for (u32 i = 0; i < 8; i++) {
        f32 a = (-60.0f + (f32)i * (270.0f / 7.0f)) * (EK_PI / 180.0f);
        xy[i * 2u] = ek_cosf(a) * 0.34f;
        xy[i * 2u + 1u] = ek_sinf(a) * 0.34f;
      }
      for (u32 i = 0; i < 8; i++) {
        f32 a = (190.0f - (f32)i * (230.0f / 7.0f)) * (EK_PI / 180.0f);
        xy[16u + i * 2u] = 0.14f + ek_cosf(a) * 0.24f;
        xy[16u + i * 2u + 1u] = -0.12f + ek_sinf(a) * 0.24f;
      }
      ek_ui_poly(&p, xy, 16, true, false);
      break;
    }
    case EK_UI_ICON_USER:
    case EK_UI_ICON_USERS: {
      f32 dx = icon == EK_UI_ICON_USERS ? -0.1f : 0.0f;
      ek_draw_ring(e, ek_ui_p(&p, dx, -0.14f), s * 0.15f - p.w * 0.5f, s * 0.15f + p.w * 0.5f, 0, 360, c);
      const f32 xy[] = { -0.3f + dx, 0.36f, -0.24f + dx, 0.16f, dx, 0.08f, 0.24f + dx, 0.16f, 0.3f + dx, 0.36f };
      ek_ui_poly(&p, xy, 5, false, false);
      if (icon == EK_UI_ICON_USERS) {
        ek_draw_ring(e, ek_ui_p(&p, 0.2f, -0.2f), s * 0.12f - p.w * 0.5f, s * 0.12f + p.w * 0.5f, -120, 120, c);
        const f32 b[] = { 0.24f, 0.04f, 0.34f, 0.12f, 0.4f, 0.3f };
        ek_ui_poly(&p, b, 3, false, false);
      }
      break;
    }
    case EK_UI_ICON_CALENDAR:
      ek_draw_rect_pro(e, (ek_rect_t){ p.cx - s * 0.36f, p.cy - s * 0.28f, s * 0.72f, s * 0.64f }, &(ek_shape_style_t){ .color = c, .outline = p.w, .radius = s * 0.07f });
      ek_ui_line(&p, -0.36f, -0.06f, 0.36f, -0.06f);
      ek_ui_line(&p, -0.15f, -0.4f, -0.15f, -0.2f);
      ek_ui_line(&p, 0.15f, -0.4f, 0.15f, -0.2f);
      break;
    case EK_UI_ICON_CLOCK:
      ek_draw_ring(e, (ek_vec2_t){ p.cx, p.cy }, s * 0.38f - p.w * 0.5f, s * 0.38f + p.w * 0.5f, 0, 360, c);
      ek_ui_line(&p, 0, 0.02f, 0, -0.2f);
      ek_ui_line(&p, 0, 0.02f, 0.14f, 0.1f);
      break;
    case EK_UI_ICON_CART: {
      const f32 xy[] = { -0.4f, -0.32f, -0.28f, -0.32f, -0.17f, 0.14f, 0.28f, 0.14f, 0.37f, -0.18f, -0.24f, -0.18f };
      ek_ui_poly(&p, xy, 6, false, false);
      ek_draw_circle(e, ek_ui_p(&p, -0.11f, 0.3f), s * 0.055f, c);
      ek_draw_circle(e, ek_ui_p(&p, 0.22f, 0.3f), s * 0.055f, c);
      break;
    }
    case EK_UI_ICON_CHART: {
      const f32 axes[] = { -0.36f, -0.36f, -0.36f, 0.36f, 0.36f, 0.36f };
      ek_ui_poly(&p, axes, 3, false, false);
      ek_ui_line(&p, -0.14f, 0.36f, -0.14f, 0.06f);
      ek_ui_line(&p, 0.06f, 0.36f, 0.06f, -0.2f);
      ek_ui_line(&p, 0.26f, 0.36f, 0.26f, -0.04f);
      break;
    }
    case EK_UI_ICON_COPY:
      ek_draw_rect_pro(e, (ek_rect_t){ p.cx - s * 0.12f, p.cy - s * 0.12f, s * 0.48f, s * 0.48f }, &(ek_shape_style_t){ .color = c, .outline = p.w, .radius = s * 0.07f });
      {
        const f32 back[] = { -0.2f, 0.24f, -0.36f, 0.24f, -0.36f, -0.36f, 0.24f, -0.36f, 0.24f, -0.2f };
        ek_ui_poly(&p, back, 5, false, false);
      }
      break;
    case EK_UI_ICON_EDIT: {
      const f32 sq[] = { 0.02f, -0.33f, -0.34f, -0.33f, -0.34f, 0.34f, 0.33f, 0.34f, 0.33f, -0.02f };
      ek_ui_poly(&p, sq, 5, false, false);
      ek_draw_line(e, ek_ui_p(&p, -0.1f, 0.12f), ek_ui_p(&p, 0.3f, -0.28f), p.w * 1.6f, c);
      break;
    }
    case EK_UI_ICON_DOWNLOAD: {
      ek_draw_arrow(e, ek_ui_p(&p, 0, -0.38f), ek_ui_p(&p, 0, 0.14f), p.w, c);
      const f32 tray[] = { -0.36f, 0.1f, -0.36f, 0.34f, 0.36f, 0.34f, 0.36f, 0.1f };
      ek_ui_poly(&p, tray, 4, false, false);
      break;
    }
    case EK_UI_ICON_LOCK:
      ek_draw_rect_pro(e, (ek_rect_t){ p.cx - s * 0.3f, p.cy - s * 0.04f, s * 0.6f, s * 0.42f }, &(ek_shape_style_t){ .color = c, .outline = p.w, .radius = s * 0.06f });
      ek_draw_ring(e, ek_ui_p(&p, 0, -0.12f), s * 0.16f - p.w * 0.5f, s * 0.16f + p.w * 0.5f, 180, 360, c);
      ek_ui_line(&p, -0.16f, -0.12f, -0.16f, -0.04f);
      ek_ui_line(&p, 0.16f, -0.12f, 0.16f, -0.04f);
      break;
    case EK_UI_ICON_LINK:
      ek_draw_ellipse_pro(e, ek_ui_p(&p, -0.13f, 0.13f), (ek_vec2_t){ s * 0.22f, s * 0.12f }, &(ek_shape_style_t){ .color = c, .outline = p.w, .rotation = -45.0f });
      ek_draw_ellipse_pro(e, ek_ui_p(&p, 0.13f, -0.13f), (ek_vec2_t){ s * 0.22f, s * 0.12f }, &(ek_shape_style_t){ .color = c, .outline = p.w, .rotation = -45.0f });
      break;
    case EK_UI_ICON_FILTER: {
      const f32 xy[] = { -0.38f, -0.32f, 0.38f, -0.32f, 0.08f, 0.04f, 0.08f, 0.34f, -0.08f, 0.26f, -0.08f, 0.04f };
      ek_ui_poly(&p, xy, 6, true, false);
      break;
    }
    case EK_UI_ICON_REFRESH: {
      ek_draw_ring(e, (ek_vec2_t){ p.cx, p.cy }, s * 0.3f - p.w * 0.5f, s * 0.3f + p.w * 0.5f, -60, 240, c);
      const f32 head[] = { 0.06f, -0.34f, 0.2f, -0.26f, 0.08f, -0.14f };
      ek_ui_poly(&p, head, 3, false, false);
      break;
    }
    case EK_UI_ICON_MAIL: {
      ek_draw_rect_pro(e, (ek_rect_t){ p.cx - s * 0.38f, p.cy - s * 0.28f, s * 0.76f, s * 0.56f }, &(ek_shape_style_t){ .color = c, .outline = p.w, .radius = s * 0.06f });
      const f32 v[] = { -0.36f, -0.24f, 0.0f, 0.04f, 0.36f, -0.24f };
      ek_ui_poly(&p, v, 3, false, false);
      break;
    }
    case EK_UI_ICON_TAG: {
      const f32 xy[] = { -0.36f, -0.36f, 0.04f, -0.36f, 0.38f, -0.02f, -0.02f, 0.38f, -0.36f, 0.04f };
      ek_ui_poly(&p, xy, 5, true, false);
      ek_draw_circle(e, ek_ui_p(&p, -0.17f, -0.17f), s * 0.05f, c);
      break;
    }
    case EK_UI_ICON_TREND_UP:
    case EK_UI_ICON_TREND_DOWN: {
      f32 k = icon == EK_UI_ICON_TREND_UP ? 1.0f : -1.0f;
      const f32 xy[] = { -0.38f, 0.22f * k, -0.1f, -0.04f * k, 0.06f, 0.1f * k, 0.36f, -0.2f * k };
      ek_ui_poly(&p, xy, 4, false, false);
      const f32 head[] = { 0.14f, -0.2f * k, 0.36f, -0.2f * k, 0.36f, 0.02f * k };
      ek_ui_poly(&p, head, 3, false, false);
      break;
    }
    case EK_UI_ICON_REPLY: {
      const f32 head[] = { -0.08f, -0.28f, -0.36f, -0.02f, -0.08f, 0.24f };
      ek_ui_poly(&p, head, 3, false, false);
      const f32 tail[] = { -0.36f, -0.02f, 0.06f, -0.02f, 0.22f, 0.04f, 0.32f, 0.16f, 0.36f, 0.32f };
      ek_ui_poly(&p, tail, 5, false, false);
      break;
    }
    case EK_UI_ICON_PACKAGE:
      ek_draw_ngon_pro(e, (ek_vec2_t){ p.cx, p.cy }, 6, s * 0.42f, &(ek_shape_style_t){ .color = c, .outline = p.w, .join = EK_JOIN_ROUND });
      ek_ui_line(&p, 0, 0, 0, 0.42f);
      ek_ui_line(&p, 0, 0, -0.36f, -0.21f);
      ek_ui_line(&p, 0, 0, 0.36f, -0.21f);
      ek_ui_line(&p, -0.18f, -0.31f, 0.18f, -0.1f);
      break;
    case EK_UI_ICON_GRID:
      for (u32 i = 0; i < 4; i++) {
        f32 x = (i & 1u) ? 0.05f : -0.37f, y = (i & 2u) ? 0.05f : -0.37f;
        ek_draw_rect_pro(e, (ek_rect_t){ p.cx + x * s, p.cy + y * s, s * 0.32f, s * 0.32f }, &(ek_shape_style_t){ .color = c, .outline = p.w, .radius = s * 0.05f });
      }
      break;
    case EK_UI_ICON_CHECK_CIRCLE: {
      ek_draw_ring(e, (ek_vec2_t){ p.cx, p.cy }, s * 0.4f - p.w * 0.5f, s * 0.4f + p.w * 0.5f, 0, 360, c);
      const f32 xy[] = { -0.17f, 0.0f, -0.05f, 0.13f, 0.18f, -0.12f };
      ek_ui_poly(&p, xy, 3, false, false);
      break;
    }
    case EK_UI_ICON_NONE:
    case EK_UI_ICON_COUNT:
      break;
  }
}

// ---------------------------------------------------------------------------
// The default look

static bool ek_ui_engine_any_radius(const f32 radii[4]) {
  return radii[0] != 0.0f || radii[1] != 0.0f || radii[2] != 0.0f || radii[3] != 0.0f;
}

// A shape of the look: nothing when its colour is fully transparent (a shape
// style takes an all-zero colour as "unset", white: a shadow faded to nothing,
// a theme's focus fill turned off).
static void ek_ui_engine_rect(ek_t *e, ek_rect_t r, const ek_shape_style_t *s) {
  if (!s->color.a && s->gradient == EK_GRADIENT_NONE && !s->texture.v) return;
  ek_draw_rect_pro(e, r, s);
}

// The default look: a drop shadow; under a
// hot box a lift (the shadow at half the fill's alpha); the fill; a faint
// light while hot; pressed, shade from the top and sides and light from the
// bottom, as deep as 0.6 of the box up to two lines; the border, with a hot
// glow; the focus fill and border, at once. Hover fades in and out, a press
// shows at once and fades after the release (ek_ui_core.c). Every colour is
// times the item's alpha (a popup fading in).
void ek_ui_draw_default(ek_t *e, const ek_ui_draw_item_t *it) {
  const ek_ui_box_desc_t *d = it->desc;
  const ek_ui_theme_t *t = it->theme;
  ek_rect_t r = it->rect;
  f32 alpha = it->alpha;
  f32 dim = (it->disabled ? 0.45f : 1.0f) * alpha;
  f32 px = it->scale;
  ek_shape_style_t shape = { .radius = d->radius };
  if (ek_ui_engine_any_radius(d->radii)) EK_MEM_COPY(shape.radii, d->radii, sizeof(shape.radii));
  bool hot_fx = (d->flags & EK_UI_HOT_EFFECTS) && !t->no_hot_effects;
  bool active_fx = (d->flags & EK_UI_ACTIVE_EFFECTS) && !t->no_active_effects;
  f32 hot = hot_fx ? it->hot * (1.0f - (active_fx ? it->active : 0.0f)) : 0.0f;
  bool gradient = d->corners[0].a || d->corners[1].a || d->corners[2].a || d->corners[3].a;
  f32 fill_a = gradient ? 1.0f : (f32)d->background.a / 255.0f;
  ek_color_t shadow = d->shadow_color.a ? d->shadow_color : t->shadow;
  if (d->shadow > 0.0f || (hot > 0.01f && fill_a > 0.0f)) {
    // Pad 8, shift (4, 4), softness 8 (its fade is 2x its softness,
    // centred on the box's edge): the box moved by half the size, fading over twice it.
    f32 sz = d->shadow > 0.0f ? d->shadow : 8.0f * px;
    f32 k = d->shadow > 0.0f ? 1.0f : 0.0f;
    k = EK_MAX(k, 0.5f * hot * fill_a);
    ek_shape_style_t s = shape;
    s.color = ek_ui_alpha(shadow, k * dim);
    s.softness = 2.0f * sz;
    // Under an opaque fill (its edge and round corners left out) there is no shadow to see: a window's isn't shaded there.
    f32 in = 1.5f + EK_MAX(shape.radius, EK_MAX(EK_MAX(shape.radii[0], shape.radii[1]), EK_MAX(shape.radii[2], shape.radii[3])));
    ek_rect_t under = { r.x + in, r.y + in, r.width - 2.0f * in, r.height - 2.0f * in };
    bool hidden = !gradient && d->background.a == 255u && dim >= 1.0f;
    if (s.color.a) ek_style_rect(e, (ek_rect_t){ r.x + sz * 0.5f, r.y + sz * 0.5f, r.width, r.height }, &s, hidden ? &under : NULL);
  }
  if (d->blur > 0.0f && alpha > 0.5f) { // frosted glass under the fill (a floating panel)
    f32 radii[4] = { shape.radius, shape.radius, shape.radius, shape.radius };
    if (ek_ui_engine_any_radius(d->radii)) EK_MEM_COPY(radii, d->radii, sizeof(radii));
    ek_draw_blur_pro(e, r, d->blur, radii);
  }
  // The fill: a colour, a corner gradient, or a picture.
  if (gradient) {
    ek_shape_style_t s = shape;
    s.gradient = EK_GRADIENT_CORNERS;
    s.color = ek_ui_alpha(d->corners[0], alpha);
    s.color2 = ek_ui_alpha(d->corners[1], alpha);
    s.corner_colors[0] = ek_ui_alpha(d->corners[2], alpha);
    s.corner_colors[1] = ek_ui_alpha(d->corners[3], alpha);
    ek_ui_engine_rect(e, r, &s);
  } else if (d->background.a) {
    ek_shape_style_t s = shape;
    s.color = ek_ui_alpha(d->background, dim);
    ek_ui_engine_rect(e, r, &s);
  }
  if (d->image.texture.v) {
    ek_shape_style_t s = shape;
    ek_color_t tint = d->image.tint;
    s.color = ek_ui_alpha((tint.r | tint.g | tint.b | tint.a) ? tint : EK_WHITE, dim);
    s.texture = d->image.texture;
    s.src = d->image.src;
    ek_ui_engine_rect(e, r, &s);
  } else if (d->image.svg.v) {
    ek_color_t tint = d->image.tint;
    ek_draw_svg(e, d->image.svg, r, ek_ui_alpha((tint.r | tint.g | tint.b | tint.a) ? tint : EK_WHITE, dim));
  }
  // Hot: a faint light (blending is linear: 1.5% white lifts #1f1f1f to #2e2e2e).
  if (hot > 0.01f) {
    ek_shape_style_t s = shape;
    s.color = ek_ui_alpha(t->hover, 0.015f * hot * alpha);
    ek_ui_engine_rect(e, r, &s);
  }
  // Pressed: sunk in.
  if (active_fx && it->active > 0.01f && r.width > 0.0f && r.height > 0.0f) {
    f32 a = it->active, em = it->text_style.size > 0.0f ? it->text_style.size : 14.0f * px;
    f32 dy = EK_MIN(0.6f * r.height * a, 2.0f * em), dx = EK_MIN(0.6f * r.width * a, 2.0f * em);
    ek_color_t dark = ek_ui_alpha(shadow, 0.5f * a * alpha), clear = ek_ui_alpha(shadow, 0.0f);
    ek_shape_style_t s = shape;
    s.gradient = EK_GRADIENT_LINEAR;
    s.angle = 90.0f;
    s.color = dark;
    s.color2 = clear;
    ek_ui_engine_rect(e, (ek_rect_t){ r.x, r.y, r.width, dy }, &s);
    s.color = ek_ui_alpha(t->hover, 0.0f);
    s.color2 = ek_ui_alpha(t->hover, 0.08f * a * alpha);
    ek_ui_engine_rect(e, (ek_rect_t){ r.x, r.y + r.height - dy, r.width, dy }, &s);
    s.angle = 0.0f;
    s.color = dark;
    s.color2 = clear;
    ek_ui_engine_rect(e, (ek_rect_t){ r.x, r.y, dx, r.height }, &s);
    s.color = clear;
    s.color2 = dark;
    ek_ui_engine_rect(e, (ek_rect_t){ r.x + r.width - dx, r.y, dx, r.height }, &s);
  }
  if (d->border.a && d->border_width > 0.0f) {
    ek_shape_style_t s = shape;
    s.color = ek_ui_alpha(d->border, dim);
    s.outline = d->border_width;
    ek_ui_engine_rect(e, r, &s);
  }
  if (hot > 0.01f) { // the hot glow on the edge
    ek_shape_style_t s = shape;
    s.color = ek_ui_alpha(t->hover, 0.06f * hot * alpha);
    s.outline = px;
    ek_ui_engine_rect(e, r, &s);
  }
  // The keyboard and gamepad focus: a tinted fill and a blue border, at once.
  if (it->nav_focus) {
    ek_shape_style_t s = shape;
    s.color = ek_ui_alpha(t->focus_overlay, alpha);
    ek_ui_engine_rect(e, r, &s);
    s.color = ek_ui_alpha(t->focus_border, alpha);
    s.outline = px;
    ek_ui_engine_rect(e, r, &s);
  }
  if (d->icon != EK_UI_ICON_NONE) {
    ek_color_t ic = d->icon_color.a ? d->icon_color : t->text;
    ek_ui_engine_icon(e, r, d->icon, d->icon_t, ek_ui_alpha(ic, dim));
  }
  if (d->draw && d->clip) { // a box that cuts its children cuts its own drawing too (a canvas zoomed past its box)
    ek_ui_draw_item_t inner = *it;
    inner.clip = ek_ui_intersect(it->clip, it->rect);
    if (inner.clip.width > 0.0f && inner.clip.height > 0.0f) {
      ek_clip_t before = ek_draw_clip(e, (ek_clip_t){ true, inner.clip });
      d->draw(e, &inner, d->user);
      ek_draw_clip(e, before);
    }
  } else if (d->draw) {
    d->draw(e, it, d->user);
  }
  if (it->text.len) {
    f32 x = r.x + d->padding.left, y = r.y + d->padding.top;
    f32 cw = r.width - d->padding.left - d->padding.right;
    f32 wrap = it->wrap > 0.0f ? it->wrap : (it->text_style.align != EK_ALIGN_START ? cw + 0.5f : 0.0f);
    ek_draw_text_pro(e, it->text, (ek_vec2_t){ x, y },
                     &(ek_text_style_t){ .font = it->text_style.font, .size = it->text_style.size,
                                         .color = ek_ui_alpha(it->text_style.color, dim), .wrap = wrap,
                                         .align = it->text_style.align });
  }
}

// The draw list in chunks, spread over the lanes with ek_lane_assist: draws
// land in the program's order whichever lane makes them, so the picture is
// the same, and the text and shapes of a big UI record in parallel.
#define EK_UI_DRAW_CHUNK 256u

typedef struct {
  ek_t *e;
  const ek_ui_draw_item_t *items;
  u32 count;
  ek_rect_t screen;
} ek_ui_engine_job_t;

static bool ek_ui_engine_rect_eq(ek_rect_t a, ek_rect_t b) {
  return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

// Nothing of the default look can show inside the item's clip: most of a long
// scrolled list. (Skins and draw callbacks may draw anywhere: never skipped.)
// Text may run past its box, down and to its right.
static bool ek_ui_engine_unseen(const ek_ui_draw_item_t *it) {
  const ek_ui_box_desc_t *d = it->desc;
  const ek_rect_t *r = &it->rect, *c = &it->clip;
  if (d->draw || it->theme->skin) return false;
  f32 around = EK_MAX(d->shadow, 8.0f * it->scale) * 4.0f; // the shadow's, or the lift's when hot
  f32 bottom = r->y + r->height;
  if (it->text.len) bottom = EK_MAX(bottom, r->y + d->padding.top + it->box->text_h);
  if (r->y > c->y + c->height + around || bottom < c->y - around) return true;
  if (it->text.len) return it->text_style.align == EK_ALIGN_START && r->x > c->x + c->width + around;
  return r->x > c->x + c->width + around || r->x + r->width < c->x - around;
}

static void ek_ui_engine_draw_chunk(void *ctx, u64 index) {
  ek_ui_engine_job_t *job = ctx;
  ek_t *e = job->e;
  u32 first = (u32)index * EK_UI_DRAW_CHUNK, last = EK_MIN(first + EK_UI_DRAW_CHUNK, job->count);
  ek_rect_t clip = job->screen;
  ek_draw_clip(e, (ek_clip_t){0});
  for (u32 i = first; i < last; i++) {
    const ek_ui_draw_item_t *it = &job->items[i];
    if (it->clip.width <= 0.0f || it->clip.height <= 0.0f || ek_ui_engine_unseen(it)) continue;
    if (!ek_ui_engine_rect_eq(it->clip, clip)) {
      clip = it->clip;
      ek_draw_clip(e, (ek_clip_t){ !ek_ui_engine_rect_eq(clip, job->screen), clip });
    }
    const ek_ui_theme_t *t = it->theme;
    if (t->skin && t->skin(e, it, t->skin_user)) continue;
    ek_ui_draw_default(e, it);
  }
}

// ek_draw_end: lay out and draw this frame's UI, if it was used.
// The dragged tab's tag shows its window live: the items of
// its panel drawn again through a camera that shrinks the panel into the
// tag's preview box, each clipped like before, moved the same way, and to the box.
static void ek_ui_engine_preview(ek_t *e, ek_ui_t *ui, const ek_ui_engine_job_t *job) {
  if (!ui->preview_window) return;
  s32 leaf = ek_ui_dock_leaf_of(ui, ui->preview_window);
  if (leaf < 0 || ui->dock[leaf].content_frame != ui->frame_index) return;
  u32 content = ui->dock[leaf].content;
  ek_rect_t src = ui->boxes[content].rect, dst = ui->boxes[ui->preview_box].rect;
  if (src.width <= 0.0f || src.height <= 0.0f || dst.width <= 0.0f) return;
  f32 zoom = dst.width / src.width;
  ek_camera2d_t cam = { .offset = { dst.x, dst.y }, .target = { src.x, src.y }, .zoom = zoom };
  EK_VIEW(e, .screen = true, .camera = &cam) {
    s32 layer = ek_draw_layer(e, 127);
    ek_clip_t before = ek_draw_clip(e, (ek_clip_t){0});
    bool aa = ek_draw_antialias(e, true);
    for (u32 i = 0; i < job->count; i++) {
      const ek_ui_draw_item_t *it = &job->items[i];
      u32 p = (u32)(it->box - ui->boxes);
      while (p && p != content) p = ui->boxes[p].parent;
      if (p != content) continue;
      ek_rect_t c = it->clip;
      c = ek_ui_intersect((ek_rect_t){ dst.x + (c.x - src.x) * zoom, dst.y + (c.y - src.y) * zoom, c.width * zoom, c.height * zoom }, dst);
      if (c.width <= 0.0f || c.height <= 0.0f) continue;
      ek_draw_clip(e, (ek_clip_t){ true, c });
      const ek_ui_theme_t *t = it->theme;
      if (t->skin && t->skin(e, it, t->skin_user)) continue;
      ek_ui_draw_default(e, it);
    }
    ek_draw_antialias(e, aa);
    ek_draw_clip(e, before);
    ek_draw_layer(e, layer);
  }
}

static void ek_ui_engine_end_frame(ek_t *e, ek_ui_t *ui);

// Layout, then the draws; timed for ek_stats.
static void ek_ui_engine_end(ek_t *e) {
  if (!e->ui || e->ui_frame != e->frame_index + 1u) return;
  ek_ui_t *ui = e->ui;
  u64 start = ek_platform_time_ns();
  ek_ui_engine_end_frame(e, ui);
  e->stats_next.ui_ms = (f32)((f64)(ek_platform_time_ns() - start) * 1e-6);
}

static void ek_ui_engine_end_frame(ek_t *e, ek_ui_t *ui) {
  ek_ui_frame_end(ui);
  sp_str_t copied = ek_ui_clipboard_out(ui);
  if (copied.len) ek_clipboard_set(e, copied);
  // The IME's window follows the caret (draw coordinates, like the mouse).
  ek_rect_t ime;
  if (ek_ui_ime_rect(ui, &ime)) {
    ek_vec2_t a = ek_window_to_draw(e, (ek_vec2_t){ ime.x, ime.y }), b = ek_window_to_draw(e, (ek_vec2_t){ ime.x + ime.width, ime.y + ime.height });
    ek_rect_t rect = { a.x, a.y, b.x - a.x, b.y - a.y };
    if (!ek_ui_engine_rect_eq(rect, e->ui_ime_rect)) {
      e->ui_ime_rect = rect;
      ek_text_input_start(e, rect);
    }
  } else {
    e->ui_ime_rect = (ek_rect_t){0};
  }
  // The mouse's shape: the UI's while it has the mouse (and back to the arrow after).
  ek_cursor_t cursor = ek_ui_cursor(ui);
  if (cursor != e->ui_cursor && (ek_ui_wants_mouse(ui) || cursor == EK_CURSOR_ARROW)) {
    e->ui_cursor = cursor;
    ek_cursor_set(e, cursor);
  }
  if (!e->render) return;
  ek_window_t w = ek_window(e);
  ek_ui_engine_job_t job = { .e = e, .screen = { 0.0f, 0.0f, (f32)w.width, (f32)w.height } };
  job.count = ek_ui_draw_items(ui, &job.items);
  e->stats_next.ui_boxes = job.count;
  if (!job.count) return;
  EK_VIEW(e, .screen = true) {
    s32 layer = ek_draw_layer(e, 127);
    ek_clip_t before = ek_draw_clip(e, (ek_clip_t){0});
    bool aa = ek_draw_antialias(e, true);
    ek_lane_assist(ek_ui_engine_draw_chunk, &job, (job.count + EK_UI_DRAW_CHUNK - 1u) / EK_UI_DRAW_CHUNK);
    ek_draw_antialias(e, aa);
    ek_draw_clip(e, before);
    ek_draw_layer(e, layer);
  }
  ek_ui_engine_preview(e, ui, &job);
}
