// Sample 10: text. The built-in fonts at several sizes, wrapping and
// alignment, Arabic and Devanagari through fallback fonts, mixed directions,
// a formatted line that changes every frame, and Slug: large text, text
// turning, and the atlas and Slug side by side at one small size.
//
// The second page (Tab) is a document under a zooming camera: the same text
// forced through the atlas (rasterized at its own size, so it blurs when the
// camera scales it) next to AUTO (Slug whenever the camera scales: exact at
// any zoom).
//
//   Tab           the other page
//   wheel, drag   zoom at the mouse, pan (second page; Space animates again)
//   Esc           quit
#include "ek.h"

typedef struct {
  ek_font_t sans, bold, mono, arabic, deva;
  f32 time;
  u32 page;
  // The zoom page's camera: animated until the wheel or a drag takes over.
  bool manual;
  f32 zoom;
  ek_vec2_t target;
} text_t;

void *ek_game_init(ek_t *e) {
  if (!ek_window_open(e, 1280, 720, "ek 10 text")) return NULL;
  text_t *t = EK_PUSH(ek_arena(e), text_t);
  t->sans = ek_font_builtin(e, EK_FONT_SANS);
  t->bold = ek_font_builtin(e, EK_FONT_SANS_BOLD);
  t->mono = ek_font_builtin(e, EK_FONT_MONO);
  t->arabic = ek_font_load(e, "data/fonts/NotoSansArabic-Regular.ttf");
  t->deva = ek_font_load(e, "data/fonts/NotoSansDevanagari-Regular.ttf");
  ek_font_add_fallback(e, t->sans, t->arabic);
  ek_font_add_fallback(e, t->sans, t->deva);
  return t;
}

static const char *text_paragraph =
  "Ek shapes every string with kb_text_shape: kerning (AV, To, Wa), ligatures (fi, fl, ffi), marks, and "
  "scripts that join or reorder. Lines wrap at break opportunities and align within the box.";

static const char *text_fine_print =
  "The fine print, at 9 px in the world: zoom in and it stays sharp on the right, where AUTO turns to Slug as "
  "soon as the camera scales the text. On the left the atlas keeps the 9 px bitmap and stretches it.";

// The document: a column of text at world position x, drawn by method.
static void text_column(ek_t *e, text_t *t, f32 x, ek_text_method_t method, const char *title) {
  ek_draw_rect(e, (ek_rect_t){ x - 12, -12, 344, 470 }, EK_COLOR(36, 40, 50, 255));
  ek_draw_text_pro(e, sp_cstr_as_str(title), (ek_vec2_t){ x, 0 },
                  &(ek_text_style_t){ .font = t->bold, .size = 20, .method = method, .color = EK_COLOR(255, 200, 120, 255) });
  ek_draw_text_pro(e, sp_cstr_as_str(text_paragraph), (ek_vec2_t){ x, 36 },
                  &(ek_text_style_t){ .size = 14, .wrap = 320, .method = method, .color = EK_COLOR(220, 225, 235, 255) });
  ek_draw_text_pro(e, sp_cstr_as_str(text_fine_print), (ek_vec2_t){ x, 150 },
                  &(ek_text_style_t){ .size = 9, .wrap = 320, .method = method, .color = EK_COLOR(170, 180, 200, 255) });
  ek_draw_text_pro(e, sp_str_lit("Ag 72"), (ek_vec2_t){ x, 210 },
                  &(ek_text_style_t){ .font = t->bold, .size = 72, .method = method });
  ek_draw_text_pro(e, sp_str_lit("\xd8\xa7\xd9\x84\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85  \xe0\xa4\xa8\xe0\xa4\xae\xe0\xa4\xb8\xe0\xa5\x8d\xe0\xa4\xa4\xe0\xa5\x87"),
                  (ek_vec2_t){ x, 320 }, &(ek_text_style_t){ .size = 18, .method = method, .color = EK_COLOR(255, 214, 140, 255) });
  ek_draw_text_pro(e, sp_str_lit("tiny 6 px: 0123456789"), (ek_vec2_t){ x, 370 },
                  &(ek_text_style_t){ .size = 6, .method = method, .color = EK_COLOR(160, 230, 170, 255) });
}

static void text_page_zoom(ek_t *e, text_t *t) {
  f32 w = (f32)ek_screen_width(e), h = (f32)ek_screen_height(e);
  ek_vec2_t mouse = ek_mouse_pos(e);
  ek_vec2_t center = { w * 0.5f, h * 0.5f };
  if (ek_key_pressed(e, EK_KEY_SPACE)) t->manual = false;
  if (!t->manual) {
    // Zoom out to the whole document, then in on the fine print where the
    // columns meet (the atlas's on the left, Slug's on the right), and back.
    f32 k = 0.5f - 0.5f * ek_cosf(t->time * 0.35f);
    t->zoom = ek_powf(2.0f, -0.6f + k * 4.0f); // 0.66x .. 10.6x
    t->target = (ek_vec2_t){ 341.0f, 220.0f - 50.0f * k };
  }
  ek_vec2_t wheel = ek_mouse_wheel(e);
  if (wheel.y != 0.0f) {
    // Zoom about the mouse: the world point under it stays under it.
    t->manual = true;
    ek_vec2_t world = { t->target.x + (mouse.x - center.x) / t->zoom, t->target.y + (mouse.y - center.y) / t->zoom };
    t->zoom = EK_CLAMP(t->zoom * ek_powf(1.2f, wheel.y), 0.25f, 40.0f);
    t->target = (ek_vec2_t){ world.x - (mouse.x - center.x) / t->zoom, world.y - (mouse.y - center.y) / t->zoom };
  }
  if (ek_mouse_down(e, EK_MOUSE_LEFT)) {
    ek_vec2_t d = ek_mouse_delta(e);
    if (d.x != 0.0f || d.y != 0.0f) t->manual = true;
    t->target.x -= d.x / t->zoom;
    t->target.y -= d.y / t->zoom;
  }
  ek_camera2d_t cam = { .offset = center, .target = t->target, .zoom = t->zoom };
  ek_clear(e, EK_COLOR(18, 20, 26, 255));
  EK_CAMERA(e, &cam) {
    text_column(e, t, 0, EK_TEXT_ATLAS, "atlas: one bitmap, stretched");
    text_column(e, t, 352, EK_TEXT_AUTO, "AUTO: Slug when scaled");
  }
  // The HUD at window pixels.
  ek_draw_rect(e, (ek_rect_t){ 0, h - 40, w, 40 }, EK_COLOR(0, 0, 0, 190));
  ek_draw_textf(e, (ek_vec2_t){ 16, h - 31 }, 15, EK_WHITE,
                "zoom {:.2}x   {}   wheel zooms at the mouse, drag pans, Space animates, Tab: the first page",
                sp_fmt_float((f64)t->zoom), sp_fmt_cstr(t->manual ? "(yours)" : "(animated)"));
}

static void text_dark(ek_t *e, ek_vec2_t at, f32 size, bool thin) {
  c8 buf[96];
  sp_str_r s = sp_fmt_buf(buf, sizeof(buf), "{} px{}: The quick brown fox, 0123456789.", sp_fmt_uint((u64)size), sp_fmt_cstr(thin ? ", contrast off" : ""));
  ek_draw_text_pro(e, s.value, at, &(ek_text_style_t){ .size = size, .color = EK_COLOR(20, 20, 24, 255), .contrast = thin ? -1.0f : 0.0f });
}

void ek_game_frame(ek_t *e, void *state) {
  text_t *t = state;
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
  if (ek_key_pressed(e, EK_KEY_TAB)) t->page ^= 1u;
  t->time += ek_frame_dt(e);

  ek_draw_begin(e);
  if (t->page == 1) {
    text_page_zoom(e, t);
    ek_draw_end(e);
    return;
  }
  ek_clear(e, EK_COLOR(24, 26, 32, 255));
  ek_draw_text_pro(e, sp_str_lit("Text in ek"), (ek_vec2_t){ 40, 24 },
                  &(ek_text_style_t){ .font = t->bold, .size = 44, .color = EK_COLOR(250, 250, 250, 255) });

  const f32 sizes[] = { 9, 11, 13, 16, 20, 24 };
  f32 y = 96;
  for (u32 i = 0; i < EK_ARRAY_COUNT(sizes); i++) {
    ek_draw_textf(e, (ek_vec2_t){ 40, y }, sizes[i], EK_COLOR(220, 222, 228, 255),
                  "{} px: The quick brown fox jumps over the lazy dog. 0123456789", sp_fmt_uint((u64)sizes[i]));
    y += sizes[i] * 1.5f;
  }

  // Slug: past 48 px, and whenever text turns or a camera scales it.
  ek_draw_text_pro(e, sp_str_lit("Slug"), (ek_vec2_t){ 880, 20 },
                  &(ek_text_style_t){ .font = t->bold, .size = 120, .color = EK_COLOR(255, 170, 90, 255) });
  ek_vec2_t pivot = { 1060, 340 };
  ek_vec2_t turning = ek_measure_text(e, sp_str_lit("turning, exact at any angle"), &(ek_text_style_t){ .size = 22 });
  ek_draw_text_pro(e, sp_str_lit("turning, exact at any angle"), pivot,
                  &(ek_text_style_t){ .size = 22, .rotation = t->time * 30.0f, .origin = { turning.x * 0.5f, turning.y * 0.5f },
                                      .color = EK_COLOR(140, 200, 255, 255) });
  ek_draw_text_pro(e, sp_str_lit("atlas 12 px: Hamburgefonstiv"), (ek_vec2_t){ 880, 162 },
                  &(ek_text_style_t){ .size = 12, .method = EK_TEXT_ATLAS });
  ek_draw_text_pro(e, sp_str_lit("Slug 12 px: Hamburgefonstiv"), (ek_vec2_t){ 880, 180 },
                  &(ek_text_style_t){ .size = 12, .method = EK_TEXT_SLUG });

  // One word through each scalable method: distance fields (built once at 40 px
  // per em, scaled) and Slug (exact). The SDF rounds the corners off.
  const ek_text_method_t methods[] = { EK_TEXT_SDF, EK_TEXT_MTSDF, EK_TEXT_SLUG };
  const char *method_names[] = { "SDF", "MTSDF", "Slug" };
  for (u32 i = 0; i < 3; i++) {
    ek_draw_text_pro(e, sp_str_lit("Mw4"), (ek_vec2_t){ 880 + (f32)i * 120, 410 },
                    &(ek_text_style_t){ .font = t->bold, .size = 44, .method = methods[i] });
    ek_draw_text_pro(e, sp_cstr_as_str(method_names[i]), (ek_vec2_t){ 880 + (f32)i * 120, 490 },
                    &(ek_text_style_t){ .size = 13, .color = EK_COLOR(160, 165, 180, 255) });
  }

  // Effects, from the distance fields: outline, shadow, glow, weight.
  const ek_text_style_t effects[] = {
    { .font = t->bold, .size = 34, .color = EK_COLOR(255, 240, 200, 255), .outline = 2.5f,
      .outline_color = EK_COLOR(200, 60, 40, 255) },
    { .font = t->bold, .size = 34, .color = EK_WHITE, .shadow = { 3, 3 }, .shadow_color = EK_COLOR(0, 0, 0, 200),
      .shadow_softness = 2.0f },
    { .font = t->bold, .size = 34, .color = EK_COLOR(230, 250, 255, 255), .shadow_color = EK_COLOR(60, 160, 255, 255),
      .shadow_softness = 8.0f, .outline = 1.0f, .outline_color = EK_COLOR(60, 160, 255, 255) },
    { .font = t->sans, .size = 34, .color = EK_COLOR(255, 220, 120, 255), .weight = 1.2f },
  };
  const char *effect_names[] = { "Outline", "Shadow", "Glow", "Heavier" };
  for (u32 i = 0; i < 4; i++) {
    ek_draw_text_pro(e, sp_cstr_as_str(effect_names[i]), (ek_vec2_t){ 40 + (f32)i * 205, 470 }, &effects[i]);
  }

  // The built-in pixel font, at whole multiples of 8 px.
  ek_font_t pixel = ek_font_builtin(e, EK_FONT_PIXEL);
  ek_draw_text_pro(e, sp_str_lit("PIXEL FONT 8px: The quick brown fox, 0123456789 !?@#"), (ek_vec2_t){ 880, 212 },
                  &(ek_text_style_t){ .font = pixel, .size = 8, .color = EK_COLOR(190, 255, 190, 255) });
  ek_draw_text_pro(e, sp_str_lit("16px: Hello, ek!"), (ek_vec2_t){ 880, 228 },
                  &(ek_text_style_t){ .font = pixel, .size = 16, .color = EK_COLOR(190, 255, 190, 255) });
  ek_draw_text_pro(e, sp_str_lit("24px {}[]"), (ek_vec2_t){ 880, 252 },
                  &(ek_text_style_t){ .font = pixel, .size = 24, .color = EK_COLOR(190, 255, 190, 255) });

  // OpenType features: what the font has, switched on and off.
  const struct { const char *text, *features; } features[] = {
    { "1/2 3/4", "frac" }, { "Small Caps", "smcp" }, { "0123 old", "onum" }, { "H2O", "subs" }, { "AV fi", "-kern -liga" },
  };
  for (u32 i = 0; i < EK_ARRAY_COUNT(features); i++) {
    f32 x = 40 + (f32)i * 165;
    ek_draw_text_pro(e, sp_cstr_as_str(features[i].text), (ek_vec2_t){ x, 250 },
                    &(ek_text_style_t){ .size = 20, .color = EK_COLOR(225, 225, 235, 255), .features = features[i].features });
    ek_draw_text_pro(e, sp_cstr_as_str(features[i].features), (ek_vec2_t){ x, 276 },
                    &(ek_text_style_t){ .font = t->mono, .size = 11, .color = EK_COLOR(130, 135, 150, 255) });
  }

  // Wrapped and aligned in a box.
  const ek_align_t aligns[] = { EK_ALIGN_LEFT, EK_ALIGN_CENTER, EK_ALIGN_RIGHT };
  for (u32 i = 0; i < 3; i++) {
    ek_rect_t b = { 40 + (f32)i * 280, 300, 260, 150 };
    ek_draw_rect(e, b, EK_COLOR(40, 44, 54, 255));
    ek_draw_text_pro(e, sp_cstr_as_str(text_paragraph), (ek_vec2_t){ b.x + 10, b.y + 10 },
                    &(ek_text_style_t){ .size = 15, .wrap = b.width - 20, .align = aligns[i],
                                        .color = EK_COLOR(200, 210, 230, 255) });
  }

  // Scripts through the fallbacks, and directions mixed on one line.
  ek_draw_text(e, "Arabic: \xd8\xa7\xd9\x84\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85 \xd8\xb9\xd9\x84\xd9\x8a\xd9\x83\xd9\x85  "
                  "Devanagari: \xe0\xa4\xa8\xe0\xa4\xae\xe0\xa4\xb8\xe0\xa5\x8d\xe0\xa4\xa4\xe0\xa5\x87 \xe0\xa4\xa6\xe0\xa5\x81\xe0\xa4\xa8\xe0\xa4\xbf\xe0\xa4\xaf\xe0\xa4\xbe",
               (ek_vec2_t){ 40, 550 }, 26, EK_COLOR(255, 214, 140, 255));
  ek_draw_text(e, "Mixed: the word \xd8\xb3\xd9\x84\xd8\xa7\xd9\x85 means peace (2024).", (ek_vec2_t){ 40, 592 }, 22,
               EK_COLOR(160, 230, 170, 255));
  ek_draw_text_pro(e, sp_str_lit("mono: for (u32 i = 0; i < n; i++) sum += a[i];"), (ek_vec2_t){ 40, 632 },
                  &(ek_text_style_t){ .font = t->mono, .size = 16, .color = EK_COLOR(150, 200, 255, 255) });
  ek_draw_textf(e, (ek_vec2_t){ 40, 670 }, 16, EK_COLOR(180, 180, 190, 255), "time {:.2} s, frame {}, {:.1} fps   Tab: the zoom page",
                sp_fmt_float((f64)t->time), sp_fmt_uint(ek_frame_index(e)), sp_fmt_float((f64)ek_fps(e)));
  // Dark on light: linear blending thins it, so it is drawn heavier (contrast); the last line without.
  ek_draw_rect(e, (ek_rect_t){ 860, 560, 380, 130 }, EK_COLOR(240, 238, 230, 255));
  const f32 dark_sizes[] = { 11, 13, 16, 13 };
  for (u32 i = 0; i < 4; i++) {
    text_dark(e, (ek_vec2_t){ 870, 566 + (f32)i * 30 }, dark_sizes[i], i == 3);
  }
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
