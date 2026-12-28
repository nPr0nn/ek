// Sample 15: vector graphics. Shapes built from lines, curves and arcs
// (ek_shape_t: hearts, SVG path data, rules for filling), joins and
// gradients on polylines, marching ants, textured shapes (rounded images),
// SVG images (our own test image and Twemoji's), and colour emoji in text
// (Twemoji's COLR font, test data: data/tests/twemoji/).
//
//   wheel zoom about the mouse   A antialiasing on/off   Space pause   R reset   Esc quit
#include "ek.h"

// The rows are laid out in a page this big, fitted to the window (any size, any content scale).
#define PAGE_W 1280.0f
#define PAGE_H 660.0f

typedef struct {
  ek_camera2d_t camera; // the wheel's zoom, in page units
  bool aliased, paused;
  f32 t;
  ek_arena_t *arena;
  ek_shape_t heart, star, rings, cloud;
  ek_texture_t photo;
  ek_svg_t badge;
  ek_svg_t emoji[8];
  u32 emoji_count;
  ek_font_t emoji_font;
} vector_t;

static const char *const emoji_files[] = { "1f600", "1f680", "2764", "1f308", "1f98a", "1f34e", "1f3ae", "1f30d" };

// A picture to fill shapes with: a warm gradient with a checker over it.
static ek_texture_t make_photo(ek_t *e) {
  enum { W = 128, H = 96 };
  u8 *px = EK_PUSH_ARRAY(ek_arena(e), u8, W * H * 4);
  for (u32 y = 0; y < H; y++) {
    for (u32 x = 0; x < W; x++) {
      u8 *p = px + (y * W + x) * 4u;
      bool check = ((x / 16u) + (y / 16u)) & 1u;
      p[0] = (u8)(120 + x);
      p[1] = (u8)(60 + y * 2u);
      p[2] = (u8)(200 - x);
      if (check) {
        p[0] = (u8)(p[0] * 3u / 4u);
        p[1] = (u8)(p[1] * 3u / 4u);
        p[2] = (u8)(p[2] * 3u / 4u);
      }
      p[3] = 255;
    }
  }
  return ek_texture_create(e, W, H, px);
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 15 vector", .width = 1280, .height = 760, .resizable = true })) {
    return NULL;
  }
  vector_t *v = EK_PUSH(ek_arena(e), vector_t);
  v->camera.zoom = 1.0f;
  v->arena = ek_arena(e);
  // A heart of cubics, about (0, 0), 80 units wide.
  v->heart = ek_shape_make(ek_arena(e), 128);
  ek_shape_move(&v->heart, (ek_vec2_t){ 0, 30 });
  ek_shape_cubic(&v->heart, (ek_vec2_t){ -50, -5 }, (ek_vec2_t){ -30, -45 }, (ek_vec2_t){ 0, -18 });
  ek_shape_cubic(&v->heart, (ek_vec2_t){ 30, -45 }, (ek_vec2_t){ 50, -5 }, (ek_vec2_t){ 0, 30 });
  ek_shape_close(&v->heart);
  // A star from SVG path data (a self-crossing pentagram: the fill rule matters).
  v->star = ek_shape_make(ek_arena(e), 64);
  ek_shape_svg_path(&v->star, sp_str_lit("M0,-40 L23.5,32.4 L-38,-12.4 L38,-12.4 L-23.5,32.4 Z"));
  // Two circles one inside the other, the same direction: nonzero fills both, even-odd makes a ring.
  v->rings = ek_shape_make(ek_arena(e), 128);
  ek_shape_circle(&v->rings, (ek_vec2_t){ 0, 0 }, 38);
  ek_shape_circle(&v->rings, (ek_vec2_t){ 0, 0 }, 22);
  // A cloud of arcs, for the dashed outline.
  v->cloud = ek_shape_make(ek_arena(e), 128);
  ek_shape_move(&v->cloud, (ek_vec2_t){ -40, 20 });
  ek_shape_arc_to(&v->cloud, (ek_vec2_t){ 16, 16 }, 0, false, true, (ek_vec2_t){ -30, -8 });
  ek_shape_arc_to(&v->cloud, (ek_vec2_t){ 22, 22 }, 0, false, true, (ek_vec2_t){ 12, -18 });
  ek_shape_arc_to(&v->cloud, (ek_vec2_t){ 18, 18 }, 0, false, true, (ek_vec2_t){ 40, 20 });
  ek_shape_close(&v->cloud);
  v->photo = make_photo(e);
  v->badge = ek_svg_load(e, "data/15_vector/badge.svg");
  for (u32 i = 0; i < EK_ARRAY_COUNT(emoji_files); i++) {
    c8 path[64];
    sp_str_r p = sp_fmt_buf(path, sizeof(path) - 1u, "data/tests/twemoji/{}.svg", sp_fmt_cstr(emoji_files[i]));
    if (p.err) continue;
    path[p.value.len] = 0;
    ek_svg_t s = ek_svg_load(e, path);
    if (s.v) v->emoji[v->emoji_count++] = s;
  }
  // Colour emoji: Twemoji's COLR font as the sans font's fallback.
  v->emoji_font = ek_font_load(e, "data/tests/twemoji/Twemoji.Mozilla.ttf");
  if (v->emoji_font.v) ek_font_add_fallback(e, ek_font_builtin(e, EK_FONT_SANS), v->emoji_font);
  return v;
}

static ek_color_t rgb(u8 r, u8 g, u8 b) {
  return EK_COLOR(r, g, b, 255);
}

static void label(ek_t *e, f32 x, f32 y, const char *text) {
  ek_draw_text(e, text, (ek_vec2_t){ x, y }, 14, EK_COLOR(160, 165, 180, 255));
}

static void row_shapes(ek_t *e, vector_t *v, f32 y, f32 t) {
  label(e, 30, y - 24, "shapes: cubics, SVG path data, nonzero vs even-odd, dashes (marching ants), textures, gradients");
  f32 cy = y + 45;
  ek_draw_shape_pro(e, &v->heart, (ek_vec2_t){ 80, cy }, 1.0f,
                    &(ek_shape_style_t){ .color = rgb(255, 120, 140), .color2 = rgb(200, 20, 60), .gradient = EK_GRADIENT_RADIAL });
  ek_draw_shape_pro(e, &v->star, (ek_vec2_t){ 190, cy }, 1.0f, &(ek_shape_style_t){ .color = rgb(250, 200, 60) });
  ek_draw_shape_pro(e, &v->star, (ek_vec2_t){ 290, cy }, 1.0f,
                    &(ek_shape_style_t){ .color = rgb(250, 200, 60), .even_odd = true });
  ek_draw_shape_pro(e, &v->rings, (ek_vec2_t){ 390, cy }, 1.0f, &(ek_shape_style_t){ .color = rgb(90, 170, 240) });
  ek_draw_shape_pro(e, &v->rings, (ek_vec2_t){ 490, cy }, 1.0f,
                    &(ek_shape_style_t){ .color = rgb(90, 170, 240), .even_odd = true });
  ek_draw_shape_pro(e, &v->cloud, (ek_vec2_t){ 600, cy + 5 }, 1.0f, &(ek_shape_style_t){ .color = rgb(70, 75, 95) });
  ek_draw_shape_pro(e, &v->cloud, (ek_vec2_t){ 600, cy + 5 }, 1.0f,
                    &(ek_shape_style_t){ .color = rgb(230, 235, 255), .outline = 2.5f, .dash = 8, .gap = 5,
                                         .dash_offset = -t * 30.0f, .cap = EK_CAP_ROUND });
  // Textured: a rounded image, a circle avatar, a textured heart, a turning n-gon.
  ek_draw_rect_pro(e, (ek_rect_t){ 680, y + 5, 110, 80 }, &(ek_shape_style_t){ .texture = v->photo, .radius = 16 });
  ek_draw_circle_pro(e, (ek_vec2_t){ 850, cy }, 40, &(ek_shape_style_t){ .texture = v->photo, .src = { 32, 16, 64, 64 } });
  ek_draw_circle_pro(e, (ek_vec2_t){ 850, cy }, 40, &(ek_shape_style_t){ .color = rgb(255, 255, 255), .outline = 3 });
  ek_draw_shape_pro(e, &v->heart, (ek_vec2_t){ 960, cy }, 1.0f, &(ek_shape_style_t){ .texture = v->photo });
  ek_draw_ngon_pro(e, (ek_vec2_t){ 1070, cy }, 6, 42,
                   &(ek_shape_style_t){ .texture = v->photo, .rotation = t * 30.0f, .color = rgb(255, 230, 200) });
  // The heart scaled and turned about its middle.
  ek_draw_shape_pro(e, &v->heart, (ek_vec2_t){ 1180, cy }, 0.6f + 0.2f * ek_sinf(t * 2.0f),
                    &(ek_shape_style_t){ .color = rgb(255, 90, 120), .rotation = 15.0f * ek_sinf(t * 3.0f) });
}

static void row_joins(ek_t *e, f32 y, f32 t) {
  label(e, 30, y - 24, "joins: round, miter, bevel; gradients along polylines; closed outlines mitre by default");
  const ek_join_t joins[3] = { EK_JOIN_ROUND, EK_JOIN_MITER, EK_JOIN_BEVEL };
  for (u32 j = 0; j < 3; j++) {
    f32 x0 = 40.0f + (f32)j * 170.0f;
    ek_vec2_t zig[5] = { { x0, y + 70 }, { x0 + 35, y + 10 }, { x0 + 70, y + 70 }, { x0 + 105, y + 20 }, { x0 + 140, y + 60 } };
    ek_draw_lines_pro(e, zig, 5, 14, false,
                      &(ek_shape_style_t){ .color = EK_COLOR(120, 200, 255, 170), .join = joins[j], .cap = EK_CAP_BUTT });
    ek_draw_lines_pro(e, zig, 5, 1, false, &(ek_shape_style_t){ .color = EK_COLOR(20, 30, 50, 255) });
  }
  // A gradient along a wave.
  ek_vec2_t wave[40];
  for (u32 i = 0; i < 40; i++) {
    f32 x = (f32)i / 39.0f;
    wave[i] = (ek_vec2_t){ 560.0f + x * 260.0f, y + 40.0f + 25.0f * ek_sinf(x * 9.0f + t * 2.0f) };
  }
  ek_draw_lines_pro(e, wave, 40, 10, false,
                    &(ek_shape_style_t){ .color = rgb(255, 90, 90), .color2 = rgb(90, 140, 255), .gradient = EK_GRADIENT_LINEAR });
  // Closed outlines: a mitred square polygon, a bevelled one; a gradient line with dashes.
  ek_vec2_t sq[4] = { { 860, y + 10 }, { 930, y + 20 }, { 920, y + 80 }, { 850, y + 70 } };
  ek_draw_polygon_pro(e, sq, 4, &(ek_shape_style_t){ .color = rgb(250, 200, 80), .outline = 8 });
  for (u32 i = 0; i < 4; i++) sq[i].x += 100.0f;
  ek_draw_polygon_pro(e, sq, 4, &(ek_shape_style_t){ .color = rgb(250, 200, 80), .outline = 8, .join = EK_JOIN_BEVEL });
  ek_draw_line_pro(e, (ek_vec2_t){ 1070, y + 20 }, (ek_vec2_t){ 1240, y + 70 }, 8,
                   &(ek_shape_style_t){ .color = rgb(120, 255, 160), .color2 = rgb(255, 120, 220), .gradient = EK_GRADIENT_LINEAR,
                                        .dash = 14, .gap = 6, .dash_offset = -t * 20.0f, .cap = EK_CAP_ROUND });
}

static void row_svg(ek_t *e, vector_t *v, f32 y, f32 t) {
  label(e, 30, y - 24, "SVG: our test image (gradients, <use>, joins, dashes, even-odd), turned; Twemoji at three sizes");
  ek_draw_svg(e, v->badge, (ek_rect_t){ 30, y, 110, 110 }, EK_WHITE);
  ek_draw_svg_pro(e, v->badge, (ek_rect_t){ 210, y + 55, 90, 90 }, (ek_vec2_t){ 45, 45 }, t * 20.0f, EK_WHITE);
  f32 x = 290;
  for (u32 i = 0; i < v->emoji_count; i++) {
    f32 size = i < 3 ? 96.0f : (i < 6 ? 48.0f : 24.0f);
    ek_draw_svg(e, v->emoji[i], (ek_rect_t){ x, y + (110.0f - size) * 0.5f, size, size }, EK_WHITE);
    x += size + 16.0f;
  }
}

static void row_emoji(ek_t *e, vector_t *v, f32 y) {
  if (!v->emoji_font.v) {
    label(e, 30, y, "colour emoji: data/tests/twemoji/Twemoji.Mozilla.ttf is missing");
    return;
  }
  label(e, 30, y - 24, "colour emoji in text (Twemoji's COLR font as a fallback): atlas when small, Slug when large");
  const char *line = "Emoji \xF0\x9F\x98\x80 \xF0\x9F\x9A\x80 \xE2\x9D\xA4\xEF\xB8\x8F \xF0\x9F\xA6\x8A \xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD "
                     "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7 \xF0\x9F\x87\xA7\xF0\x9F\x87\xB7 \xF0\x9F\x8E\xAE";
  ek_draw_text(e, line, (ek_vec2_t){ 30, y }, 16, EK_WHITE);
  ek_draw_text(e, line, (ek_vec2_t){ 30, y + 26 }, 32, EK_WHITE);
  ek_draw_text_pro(e, sp_str_lit("\xF0\x9F\x98\x80\xF0\x9F\xA6\x8A\xF0\x9F\x8C\x8D"), (ek_vec2_t){ 720, y - 10 },
                   &(ek_text_style_t){ .size = 72, .method = EK_TEXT_SLUG });
}

void ek_game_frame(ek_t *e, void *state) {
  vector_t *v = state;
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
  if (ek_key_pressed(e, EK_KEY_A)) v->aliased = !v->aliased;
  if (ek_key_pressed(e, EK_KEY_SPACE)) v->paused = !v->paused;
  if (ek_key_pressed(e, EK_KEY_R)) v->camera = (ek_camera2d_t){ .zoom = 1.0f };
  if (!v->paused) v->t += ek_frame_dt(e);
  // The page fitted to the window, then the wheel's zoom about the mouse inside it.
  ek_camera2d_t fit = ek_camera2d_fit((ek_vec2_t){ PAGE_W, PAGE_H },
                                      (ek_vec2_t){ (f32)ek_screen_width(e), (f32)ek_screen_height(e) - 40.0f });
  f32 wheel = ek_mouse_wheel(e).y;
  if (wheel != 0.0f) {
    ek_vec2_t m = ek_camera2d_to_world(&fit, ek_mouse_pos(e)), before = ek_camera2d_to_world(&v->camera, m);
    v->camera.zoom = EK_CLAMP(v->camera.zoom * ek_powf(1.25f, wheel), 0.25f, 64.0f);
    v->camera.offset = m;
    v->camera.target = before;
  }
  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(24, 26, 32, 255));
  ek_camera2d_t camera = { .offset = ek_camera2d_to_screen(&fit, v->camera.offset), .target = v->camera.target,
                           .zoom = fit.zoom * (v->camera.zoom != 0.0f ? v->camera.zoom : 1.0f) };
  EK_CAMERA(e, &camera) {
    EK_ANTIALIAS(e, !v->aliased) {
      row_shapes(e, v, 50, v->t);
      row_joins(e, 210, v->t);
      row_svg(e, v, 360, v->t);
      row_emoji(e, v, 530);
    }
  }
  ek_draw_textf(e, (ek_vec2_t){ 30, (f32)ek_screen_height(e) - 30 }, 14, EK_COLOR(160, 165, 180, 255),
                "wheel zoom ({}x)   A antialiasing {}   Space pause   R reset   Esc quit", sp_fmt_float((f64)v->camera.zoom),
                sp_fmt_cstr(v->aliased ? "off" : "on"));
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
