// Sample 14: vector shapes. Rectangles (rounded, outlined, gradients, soft
// shadows, rotated), circles, ellipses, rings, arcs and pies, regular polygons,
// triangles, lines with caps and dashes, arrows, translucent polylines,
// splines and filled polygons, all from distances evaluated per pixel.
//
//   wheel zoom about the mouse (the edges stay exact)   A antialiasing on/off
//   Space pause the animation   R reset the zoom   Esc quit
#include "ek.h"

// The rows are laid out in a page this big, fitted to the window (any size, any content scale).
#define PAGE_W 1280.0f
#define PAGE_H 640.0f

typedef struct {
  ek_camera2d_t camera; // the wheel's zoom, in page units
  bool aliased;
  bool paused;
  f32 t;
} shapes_t;

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 14 shapes", .width = 1280, .height = 760, .resizable = true })) {
    return NULL;
  }
  shapes_t *s = EK_PUSH(ek_arena(e), shapes_t);
  s->camera.zoom = 1.0f;
  return s;
}

static ek_color_t rgb(u8 r, u8 g, u8 b) {
  return EK_COLOR(r, g, b, 255);
}

static void label(ek_t *e, f32 x, f32 y, const char *text) {
  ek_draw_text(e, text, (ek_vec2_t){ x, y }, 14, EK_COLOR(160, 165, 180, 255));
}

static void row_rects(ek_t *e, f32 y, f32 t) {
  label(e, 30, y - 24, "rects: plain, rounded, per corner, outline, gradients, shadow, rotated");
  ek_draw_rect(e, (ek_rect_t){ 30, y, 100, 70 }, rgb(230, 90, 80));
  ek_draw_rect_pro(e, (ek_rect_t){ 150, y, 100, 70 }, &(ek_shape_style_t){ .color = rgb(240, 160, 60), .radius = 18 });
  ek_draw_rect_pro(e, (ek_rect_t){ 270, y, 100, 70 },
                   &(ek_shape_style_t){ .color = rgb(230, 210, 80), .radii = { 35, 0, 35, 0 } });
  ek_draw_rect_pro(e, (ek_rect_t){ 390, y, 100, 70 },
                   &(ek_shape_style_t){ .color = rgb(120, 210, 120), .radius = 12, .outline = 4 });
  ek_draw_rect_pro(e, (ek_rect_t){ 510, y, 100, 70 },
                   &(ek_shape_style_t){ .color = rgb(90, 160, 240), .color2 = rgb(200, 90, 230), .radius = 10,
                                        .gradient = EK_GRADIENT_LINEAR, .angle = 45.0f + t * 40.0f });
  ek_draw_rect_pro(e, (ek_rect_t){ 630, y, 100, 70 },
                   &(ek_shape_style_t){ .color = rgb(255, 80, 80), .color2 = rgb(80, 255, 80),
                                        .corner_colors = { rgb(80, 80, 255), rgb(255, 255, 80) },
                                        .gradient = EK_GRADIENT_CORNERS, .radius = 6 });
  // A UI card: a soft shadow under a rounded panel with a border.
  ek_draw_rect_pro(e, (ek_rect_t){ 756, y + 8, 100, 70 },
                   &(ek_shape_style_t){ .color = EK_COLOR(0, 0, 0, 160), .radius = 14, .softness = 14 });
  ek_draw_rect_pro(e, (ek_rect_t){ 750, y, 100, 70 }, &(ek_shape_style_t){ .color = rgb(52, 56, 68), .radius = 14 });
  ek_draw_rect_pro(e, (ek_rect_t){ 750, y, 100, 70 },
                   &(ek_shape_style_t){ .color = rgb(110, 120, 150), .radius = 14, .outline = 1.5f });
  ek_draw_rect_pro(e, (ek_rect_t){ 930, y + 35, 90, 50 },
                   &(ek_shape_style_t){ .color = rgb(80, 200, 220), .radius = 8, .rotation = t * 60.0f, .origin = { 45, 25 } });
}

static void row_round(ek_t *e, f32 y, f32 t) {
  label(e, 30, y - 24, "circles, ellipses, rings, arcs, pies, n-gons, triangles");
  ek_draw_circle(e, (ek_vec2_t){ 70, y + 35 }, 35, rgb(230, 90, 80));
  ek_draw_circle_pro(e, (ek_vec2_t){ 160, y + 35 }, 35, &(ek_shape_style_t){ .color = rgb(240, 160, 60), .outline = 3 });
  ek_draw_circle_pro(e, (ek_vec2_t){ 250, y + 35 }, 35,
                     &(ek_shape_style_t){ .color = rgb(255, 250, 200), .color2 = rgb(240, 100, 40), .gradient = EK_GRADIENT_RADIAL });
  ek_draw_ellipse_pro(e, (ek_vec2_t){ 350, y + 35 }, (ek_vec2_t){ 50, 25 },
                      &(ek_shape_style_t){ .color = rgb(120, 210, 120), .rotation = t * 30.0f });
  ek_draw_ring(e, (ek_vec2_t){ 460, y + 35 }, 22, 35, 0, 360, rgb(90, 160, 240));
  ek_draw_ring(e, (ek_vec2_t){ 550, y + 35 }, 28, 35, -90, -90 + 270 * (0.5f + 0.5f * ek_sinf(t)), rgb(200, 90, 230));
  ek_draw_ring(e, (ek_vec2_t){ 640, y + 35 }, 0, 35, 30 + t * 50, 300 + t * 50, rgb(240, 200, 70));
  for (u32 n = 3; n <= 6; n++) {
    ek_draw_ngon_pro(e, (ek_vec2_t){ 730 + (f32)(n - 3) * 70, y + 35 }, n, 30,
                     &(ek_shape_style_t){ .color = rgb((u8)(60 * n), 180, (u8)(255 - 30 * n)), .rotation = t * 20.0f,
                                          .outline = n % 2 ? 0.0f : 4.0f });
  }
  ek_draw_triangle_pro(e, (ek_vec2_t){ 1050, y }, (ek_vec2_t){ 1110, y + 70 }, (ek_vec2_t){ 990, y + 70 },
                       &(ek_shape_style_t){ .color = rgb(255, 60, 60), .color2 = rgb(60, 255, 60),
                                            .corner_colors = { rgb(60, 100, 255) }, .gradient = EK_GRADIENT_CORNERS });
  ek_draw_triangle_pro(e, (ek_vec2_t){ 1180, y }, (ek_vec2_t){ 1230, y + 70 }, (ek_vec2_t){ 1130, y + 70 },
                       &(ek_shape_style_t){ .color = rgb(230, 230, 240), .outline = 3 });
}

static void row_lines(ek_t *e, f32 y, f32 t) {
  label(e, 30, y - 24, "lines: widths, caps, dashes, arrows, translucent polylines (every pixel once)");
  for (u32 i = 0; i < 5; i++) {
    f32 w = 1.0f + (f32)i * 2.0f;
    ek_draw_line(e, (ek_vec2_t){ 30, y + (f32)i * 16 }, (ek_vec2_t){ 160, y + 6 + (f32)i * 16 }, w, rgb(220, 220, 230));
  }
  const ek_cap_t caps[3] = { EK_CAP_BUTT, EK_CAP_ROUND, EK_CAP_SQUARE };
  for (u32 i = 0; i < 3; i++) {
    f32 ly = y + 8 + (f32)i * 28;
    ek_draw_line_pro(e, (ek_vec2_t){ 200, ly }, (ek_vec2_t){ 300, ly }, 14, &(ek_shape_style_t){ .color = rgb(90, 160, 240), .cap = caps[i] });
    ek_draw_line(e, (ek_vec2_t){ 200, ly }, (ek_vec2_t){ 300, ly }, 1, rgb(255, 80, 80));
  }
  ek_draw_line_pro(e, (ek_vec2_t){ 340, y + 10 }, (ek_vec2_t){ 500, y + 10 }, 4,
                   &(ek_shape_style_t){ .color = rgb(240, 200, 70), .dash = 12, .gap = 6 });
  ek_draw_line_pro(e, (ek_vec2_t){ 340, y + 40 }, (ek_vec2_t){ 500, y + 70 }, 8,
                   &(ek_shape_style_t){ .color = rgb(120, 210, 120), .dash = 1, .gap = 14, .cap = EK_CAP_ROUND });
  ek_draw_arrow(e, (ek_vec2_t){ 540, y + 70 }, (ek_vec2_t){ 540 + 60 * ek_cosf(t), y + 35 + 30 * ek_sinf(t) }, 3, rgb(230, 230, 240));
  ek_draw_arrow(e, (ek_vec2_t){ 620, y + 60 }, (ek_vec2_t){ 720, y + 10 }, 6, rgb(240, 120, 80));
  // A zigzag, half transparent: joins don't darken.
  ek_vec2_t zig[9];
  for (u32 i = 0; i < 9; i++) zig[i] = (ek_vec2_t){ 760 + (f32)i * 30, y + (i % 2 ? 70.0f : 0.0f) + 6 * ek_sinf(t + (f32)i) };
  ek_draw_lines(e, zig, 9, 16, EK_COLOR(90, 200, 255, 140));
  ek_vec2_t box[5] = { { 1060, y }, { 1180, y + 10 }, { 1200, y + 70 }, { 1100, y + 60 }, { 1080, y + 30 } };
  ek_draw_lines_pro(e, box, 5, 5, true, &(ek_shape_style_t){ .color = EK_COLOR(255, 120, 200, 170), .dash = 18, .gap = 8, .cap = EK_CAP_BUTT });
}

static void row_curves(ek_t *e, f32 y, f32 t) {
  label(e, 30, y - 24, "splines (Catmull-Rom, B-spline, Bezier), filled polygons (concave, self-crossing)");
  ek_vec2_t pts[6];
  for (u32 i = 0; i < 6; i++) pts[i] = (ek_vec2_t){ 30 + (f32)i * 50, y + 40 + 35 * ek_sinf(t * 1.3f + (f32)i * 1.1f) };
  ek_draw_spline(e, EK_SPLINE_CATMULL_ROM, pts, 6, 4, rgb(240, 160, 60));
  ek_draw_spline(e, EK_SPLINE_BASIS, pts, 6, 2, rgb(90, 160, 240));
  for (u32 i = 0; i < 6; i++) ek_draw_circle(e, pts[i], 4, rgb(230, 230, 240));
  ek_vec2_t cubic[4] = { { 330, y + 70 }, { 360, y - 20 + 30 * ek_sinf(t) }, { 460, y + 100 }, { 500, y + 10 } };
  ek_draw_spline_pro(e, EK_SPLINE_BEZIER_CUBIC, cubic, 4, 6, &(ek_shape_style_t){ .color = rgb(120, 210, 120), .cap = EK_CAP_BUTT });
  ek_draw_lines(e, cubic, 4, 1, EK_COLOR(120, 210, 120, 120));
  // A five-pointed star: concave, as one polygon.
  ek_vec2_t star[10];
  for (u32 i = 0; i < 10; i++) {
    f32 a = (f32)i * 0.6283185f - 1.5707963f + t * 0.3f, r = i % 2 ? 18.0f : 45.0f;
    star[i] = (ek_vec2_t){ 600 + r * ek_cosf(a), y + 40 + r * ek_sinf(a) };
  }
  ek_draw_polygon(e, star, 10, rgb(240, 200, 70));
  ek_draw_polygon_pro(e, star, 10, &(ek_shape_style_t){ .color = rgb(150, 90, 20), .outline = 2 });
  // A pentagram drawn in one stroke order: it crosses itself (nonzero fills the middle).
  ek_vec2_t gram[5];
  for (u32 i = 0; i < 5; i++) {
    f32 a = (f32)(i * 2u) * 1.2566371f - 1.5707963f;
    gram[i] = (ek_vec2_t){ 720 + 45 * ek_cosf(a), y + 42 + 45 * ek_sinf(a) };
  }
  ek_draw_polygon(e, gram, 5, rgb(200, 90, 230));
  // A blob from many points.
  ek_vec2_t blob[48];
  for (u32 i = 0; i < 48; i++) {
    f32 a = (f32)i * 0.1308997f, r = 38 + 8 * ek_sinf(a * 5.0f + t * 2.0f);
    blob[i] = (ek_vec2_t){ 850 + r * ek_cosf(a), y + 40 + r * ek_sinf(a) };
  }
  ek_draw_polygon_pro(e, blob, 48, &(ek_shape_style_t){ .color = EK_COLOR(90, 200, 160, 200) });
  ek_draw_lines_pro(e, blob, 48, 2, true, &(ek_shape_style_t){ .color = rgb(230, 250, 240) });
  // A glow: the same circle soft and big under a sharp one.
  ek_draw_circle_pro(e, (ek_vec2_t){ 1000, y + 40 }, 34, &(ek_shape_style_t){ .color = EK_COLOR(255, 120, 60, 200), .softness = 30 });
  ek_draw_circle(e, (ek_vec2_t){ 1000, y + 40 }, 16, rgb(255, 230, 200));
  ek_draw_ring_pro(e, (ek_vec2_t){ 1130, y + 40 }, 25, 38, 0, 360,
                   &(ek_shape_style_t){ .color = rgb(255, 255, 255), .color2 = rgb(60, 60, 255), .gradient = EK_GRADIENT_LINEAR, .angle = t * 90.0f });
}

void ek_game_frame(ek_t *e, void *state) {
  shapes_t *s = state;
  if (!s) return;
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
  if (ek_key_pressed(e, EK_KEY_A)) s->aliased = !s->aliased;
  if (ek_key_pressed(e, EK_KEY_SPACE)) s->paused = !s->paused;
  if (ek_key_pressed(e, EK_KEY_R)) s->camera = (ek_camera2d_t){ .zoom = 1.0f };
  if (!s->paused) s->t += ek_frame_dt(e);
  // The page fitted to the window, then the wheel's zoom inside it.
  ek_camera2d_t fit = ek_camera2d_fit((ek_vec2_t){ PAGE_W, PAGE_H },
                                      (ek_vec2_t){ (f32)ek_screen_width(e), (f32)ek_screen_height(e) - 40.0f });
  // Zoom about the mouse: the world point under it stays under it.
  f32 wheel = ek_mouse_wheel(e).y;
  if (wheel != 0.0f) {
    ek_vec2_t m = ek_camera2d_to_world(&fit, ek_mouse_pos(e)), before = ek_camera2d_to_world(&s->camera, m);
    s->camera.zoom = EK_CLAMP(s->camera.zoom * ek_powf(1.25f, wheel), 0.25f, 64.0f);
    s->camera.offset = m;
    s->camera.target = before;
  }

  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(24, 26, 32, 255));
  ek_camera2d_t camera = { .offset = ek_camera2d_to_screen(&fit, s->camera.offset), .target = s->camera.target,
                           .zoom = fit.zoom * (s->camera.zoom != 0.0f ? s->camera.zoom : 1.0f) };
  EK_CAMERA(e, &camera) {
    EK_ANTIALIAS(e, !s->aliased) {
      row_rects(e, 60, s->t);
      row_round(e, 210, s->t);
      row_lines(e, 360, s->t);
      row_curves(e, 520, s->t);
    }
  }
  ek_draw_textf(e, (ek_vec2_t){ 30, (f32)ek_screen_height(e) - 30 }, 14, EK_COLOR(130, 135, 150, 255),
                "wheel zoom ({}x)   A antialiasing {}   Space pause   R reset   Esc quit", sp_fmt_float((f64)s->camera.zoom),
                sp_fmt_cstr(s->aliased ? "off" : "on"));
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
