// Sample 25: LaTeX math typesetting, 3Blue1Brown-style formula morphs,
// Shape <-> Text <-> Formula morphing, and 3D Mesh <-> 2D Shape morphing.
//
// Tabs (1-4 or click the top bar):
//   1. Formula Morphs  — Write, TransformMatchingTex (\ek{key} + LCS), Replace, gallery
//   2. Shape <-> Text  — Star <-> "ek math" <-> Euler's identity <-> Circle
//   3. 3D Mesh <-> 2D  — Live 3D Torus morphing into a 2D Star & extruded \pi, plus 3D->2D silhouette morph
//   4. LaTeX Studio    — Live editable LaTeX input with ek_ui_latex preview & error highlight
//
// Controls: Space play/pause, Left/Right scrub, Home the start, 1-4 switch tabs, H hide UI; the wheel zooms about the mouse
// (glyphs stay exact while they morph), right or middle drag pans, Z resets the view; F9 (or the bar's
// Record button) records the window to math_N.mp4 (sample 23's live capture; H hides the bar first).
#include "ek.h"

#define STAGE_W 1280.0f
#define STAGE_H 720.0f

typedef struct {
  u32 tab;
  f32 t;
  bool paused, hide_ui;
  // Tab 1: cached math layouts
  ek_latex_layout_t euler, pyth_a, pyth_b, quad_a, quad_b, gauss, basel, matrix;
  // Tab 2: Shape <-> Text <-> Formula morphs
  ek_shape_t star_shape, text_shape, math_shape, circle_shape;
  ek_morph_t m_star_text, m_text_math, m_math_circle, m_circle_star;
  // Tab 3: 3D Mesh <-> 2D Shape morphing
  ek_mesh_data_t torus_data, star_3d_data, pi_3d_data;
  ek_mesh_morph_t mm_torus_star, mm_star_pi;
  ek_mesh_t morph_mesh_a, morph_mesh_b;
  ek_vec3_t *tmp_pos_a, *tmp_norm_a;
  ek_vec3_t *tmp_pos_b, *tmp_norm_b;
  ek_material_t mat_3d;
  ek_camera3d_t cam3d;
  f32 morph3d_t;
  bool morph3d_auto;
  // Tab 4: Live LaTeX Studio
  c8 live_tex[512];
  u32 live_len;
  f32 live_size;
  // A 2D camera over the formula tabs: zoom into glyphs while they morph (they stay exact: Slug).
  f32 zoom;
  ek_vec2_t target;   // the stage point at the window's top left
  // Live recording (sample 23's capture): math_N.mp4 in the working directory.
  u32 clip_number;
  char last_path[64];
} math_demo_t;

// Start or stop a live recording of the window: H.264 .mp4, no sound (this sample makes none).
static void toggle_recording(ek_t *e, math_demo_t *s) {
  if (ek_capturing(e)) {
    ek_capture_stop(e);
    return;
  }
  s->clip_number++;
  sp_str_r pr = sp_fmt_buf(s->last_path, sizeof(s->last_path) - 1u, "math_{}.mp4", sp_fmt_uint(s->clip_number));
  if (pr.err) return;
  s->last_path[pr.value.len] = '\0';
  ek_capture_start(e, s->last_path, &(ek_capture_t){ .quality = 85, .no_audio = true });
}

static const ek_color_t BG     = { 0x12, 0x14, 0x1c, 255 };
static const ek_color_t INK    = { 0xf2, 0xf0, 0xe8, 255 };
static const ek_color_t BLUE   = { 0x58, 0xc4, 0xdd, 255 };
static const ek_color_t YELLOW = { 0xf5, 0xc5, 0x42, 255 };
static const ek_color_t PINK   = { 0xfc, 0x62, 0x8b, 255 };
static const ek_color_t GREEN  = { 0x83, 0xc1, 0x67, 255 };

static ek_shape_t make_star(ek_arena_t *arena, ek_vec2_t center, f32 outer_r, f32 inner_r, u32 points) {
  ek_shape_t s = ek_shape_make(arena, points * 2u + 4u);
  ek_vec2_t pts[32];
  u32 n = EK_MIN(points * 2u, 32u);
  for (u32 i = 0; i < n; i++) {
    f32 a = -EK_PI * 0.5f + (f32)i * (2.0f * EK_PI / (f32)n);
    f32 r = (i & 1u) ? inner_r : outer_r;
    pts[i] = (ek_vec2_t){ center.x + ek_cosf(a) * r, center.y + ek_sinf(a) * r };
  }
  ek_shape_polygon(&s, pts, n, true);
  return s;
}

static void center_shape(ek_shape_t *s, ek_vec2_t target) {
  if (!s->curve_count) return;
  f32 cx = s->bounds.x + s->bounds.width * 0.5f;
  f32 cy = s->bounds.y + s->bounds.height * 0.5f;
  ek_affine_t tr = { { 1.0f, 0.0f, target.x - cx, 0.0f, 1.0f, target.y - cy } };
  ek_shape_transform(s, &tr);
}

void *ek_game_init(ek_t *e) {
  ek_window_open_pro(e, &(ek_window_config_t){
    .title = "ek — 25 math & morphs", .width = 1280, .height = 720, .resizable = true,
  });
  // No canvas: the 1280x720 stage is fitted to the window by a camera, so a
  // fullscreen window rasterizes at its own pixels (Slug's edges stay one pixel
  // wide) instead of scaling up a 1280x720 image.

  math_demo_t *s = EK_PUSH(ek_arena(e), math_demo_t);
  s->morph3d_auto = true;
  s->live_size = 56.0f;

  // Preload Latin Modern Math & cache Tab 1 layouts.
  ek_font_math(e);
  ek_latex_style_t def = { .size = 64.0f, .color = INK };
  s->euler  = ek_latex_layout(e, ek_arena(e), sp_str_lit("\\color{cyan}e^{\\color{gold}i\\pi} \\color{white}+ 1 = 0"), &def);
  s->pyth_a = ek_latex_layout(e, ek_arena(e), sp_str_lit("\\ek{a}{\\color{cyan}a^2} + \\ek{b}{\\color{pink}b^2} = \\ek{c}{\\color{gold}c^2}"), &def);
  s->pyth_b = ek_latex_layout(e, ek_arena(e), sp_str_lit("\\ek{c}{\\color{gold}c} = \\sqrt{\\ek{a}{\\color{cyan}a^2} + \\ek{b}{\\color{pink}b^2}}"), &def);
  s->quad_a = ek_latex_layout(e, ek_arena(e), sp_str_lit("\\ek{a}{a}\\ek{x}{x}^2 + \\ek{b}{b}x + \\ek{c}{c} = 0"), &def);
  s->quad_b = ek_latex_layout(e, ek_arena(e), sp_str_lit("\\ek{x}{x} = \\frac{-\\ek{b}{b} \\pm \\sqrt{b^2 - 4\\ek{a}{a}\\ek{c}{c}}}{2a}"), &def);
  s->gauss  = ek_latex_layout(e, ek_arena(e), sp_str_lit("\\int_{-\\infty}^{\\infty} e^{-x^2}\\,dx = \\sqrt{\\pi}"), &def);
  s->basel  = ek_latex_layout(e, ek_arena(e), sp_str_lit("\\sum_{n=1}^{\\infty} \\frac{1}{n^2} = \\frac{\\pi^2}{6}"), &def);
  s->matrix = ek_latex_layout(e, ek_arena(e), sp_str_lit("R(\\theta) = \\begin{pmatrix} \\cos\\theta & -\\sin\\theta \\\\ \\sin\\theta & \\cos\\theta \\end{pmatrix}"), &def);

  // Tab 2: Shape <-> Text <-> Formula morphs centred at (640, 360).
  ek_vec2_t mid = { STAGE_W * 0.5f, 360.0f };
  s->star_shape = make_star(ek_arena(e), mid, 140.0f, 58.0f, 5u);
  s->text_shape = ek_shape_from_text(e, ek_arena(e), sp_str_lit("ek math"), (ek_vec2_t){0},
                                     &(ek_text_style_t){ .font = ek_font_builtin(e, EK_FONT_SANS_BOLD), .size = 128.0f });
  center_shape(&s->text_shape, mid);
  s->math_shape = ek_shape_from_math(e, ek_arena(e), sp_str_lit("e^{i\\pi} + 1 = 0"), (ek_vec2_t){0},
                                     &(ek_latex_style_t){ .size = 112.0f });
  center_shape(&s->math_shape, mid);
  s->circle_shape = ek_shape_make(ek_arena(e), 64);
  ek_shape_circle(&s->circle_shape, mid, 120.0f);

  s->m_star_text   = ek_morph_make(ek_arena(e), &s->star_shape,   &s->text_shape,   EK_MORPH_SAMPLES);
  s->m_text_math   = ek_morph_make(ek_arena(e), &s->text_shape,   &s->math_shape,   EK_MORPH_SAMPLES);
  s->m_math_circle = ek_morph_make(ek_arena(e), &s->math_shape,   &s->circle_shape, EK_MORPH_SAMPLES);
  s->m_circle_star = ek_morph_make(ek_arena(e), &s->circle_shape, &s->star_shape,   EK_MORPH_SAMPLES);

  // Tab 3: 3D Mesh <-> 2D Shape & Formula morphs!
  s->torus_data = ek_mesh_gen_torus(ek_arena(e), 1.15f, 0.40f, 28, 16);
  ek_shape_t star2d = make_star(ek_arena(e), (ek_vec2_t){ 0, 0 }, 1.55f, 0.65f, 5u);
  s->star_3d_data = ek_mesh_data_from_shape(ek_arena(e), &star2d, 1.0f, 0.08f);
  ek_shape_t pi2d = ek_shape_from_math(e, ek_arena(e), sp_str_lit("\\pi"), (ek_vec2_t){0}, &(ek_latex_style_t){ .size = 2.6f });
  s->pi_3d_data = ek_mesh_data_from_shape(ek_arena(e), &pi2d, 1.0f, 0.24f);

  s->mm_torus_star = ek_mesh_morph_make(ek_arena(e), &s->torus_data, &s->star_3d_data);
  s->mm_star_pi    = ek_mesh_morph_make(ek_arena(e), &s->star_3d_data, &s->pi_3d_data);

  if (s->mm_torus_star.vertex_count) {
    s->tmp_pos_a  = EK_PUSH_ARRAY(ek_arena(e), ek_vec3_t, s->mm_torus_star.vertex_count);
    s->tmp_norm_a = EK_PUSH_ARRAY(ek_arena(e), ek_vec3_t, s->mm_torus_star.vertex_count);
    ek_mesh_data_t init_a = ek_mesh_morph_eval(&s->mm_torus_star, 0.0f, s->tmp_pos_a, s->tmp_norm_a);
    s->morph_mesh_a = ek_mesh_create(e, &init_a);
  }
  if (s->mm_star_pi.vertex_count) {
    s->tmp_pos_b  = EK_PUSH_ARRAY(ek_arena(e), ek_vec3_t, s->mm_star_pi.vertex_count);
    s->tmp_norm_b = EK_PUSH_ARRAY(ek_arena(e), ek_vec3_t, s->mm_star_pi.vertex_count);
    ek_mesh_data_t init_b = ek_mesh_morph_eval(&s->mm_star_pi, 0.0f, s->tmp_pos_b, s->tmp_norm_b);
    s->morph_mesh_b = ek_mesh_create(e, &init_b);
  }
  s->mat_3d = ek_material_create(e, &(ek_material_config_t){
    .color = BLUE, .metallic = 0.22f, .roughness = 0.30f, .double_sided = true,
  });
  s->cam3d = (ek_camera3d_t){ .position = { 0.0f, 0.8f, 4.6f }, .target = { 0.0f, 0.0f, 0.0f }, .fov = 45.0f };

  // Tab 4: Live LaTeX Studio initial equation.
  const char *init_tex = "f(x) = \\frac{1}{\\sigma\\sqrt{2\\pi}} e^{-\\frac{1}{2}\\left(\\frac{x-\\mu}{\\sigma}\\right)^2}";
  u32 n = 0;
  while (init_tex[n] && n + 1u < sizeof(s->live_tex)) { s->live_tex[n] = init_tex[n]; n++; }
  s->live_tex[n] = 0;
  s->live_len = n;
  return s;
}

static void draw_centered_math(ek_t *e, const ek_latex_layout_t *lay, ek_vec2_t center, f32 size) {
  f32 w = lay->width * size, h = (lay->ascent + lay->descent) * size;
  ek_draw_latex_layout(e, lay, (ek_vec2_t){ center.x - w * 0.5f, center.y - h * 0.5f }, &(ek_latex_style_t){ .size = size });
}

static void draw_tab_formulas(ek_t *e, math_demo_t *s) {
  f32 cycle = 16.0f;
  f32 t = ek_fmodf(s->t, cycle);
  if (t < 0.0f) t += cycle;
  ek_timeline_t tl = ek_timeline(t);

  f32 s0 = ek_timeline_end(&tl);
  f32 w_euler = ek_timeline_play(&tl, 2.5f, EK_EASE_LINEAR);
  ek_timeline_wait(&tl, 1.5f);
  f32 s1 = ek_timeline_end(&tl);
  f32 m_pyth = ek_timeline_play(&tl, 2.2f, EK_EASE_IN_OUT_CUBIC);
  ek_timeline_wait(&tl, 1.8f);
  f32 s2 = ek_timeline_end(&tl);
  f32 m_quad = ek_timeline_play(&tl, 2.4f, EK_EASE_IN_OUT_CUBIC);
  ek_timeline_wait(&tl, 1.6f);
  f32 s3 = ek_timeline_end(&tl);
  ek_timeline_wait(&tl, 4.0f);

  const char *label = "";
  f32 sz = 78.0f;
  if (t >= s0 && t < s1) {
    label = "EK_MORPH_WRITE — Euler's Identity (outlines write in, then Slug fill)";
    f32 w = s->euler.width * sz, h = (s->euler.ascent + s->euler.descent) * sz;
    ek_draw_latex_morph(e, NULL, &s->euler, (ek_vec2_t){ (STAGE_W - w) * 0.5f, 320.0f - h * 0.5f },
                       &(ek_latex_style_t){ .size = sz, .color = INK }, w_euler, EK_MORPH_WRITE);
  } else if (t >= s1 && t < s2) {
    label = "EK_MORPH_MATCH — Pythagoras (TransformMatchingTex with \\ek{key} tags)";
    f32 w = (s->pyth_a.width + (s->pyth_b.width - s->pyth_a.width) * m_pyth) * sz;
    f32 h = ((s->pyth_a.ascent + s->pyth_a.descent) + ((s->pyth_b.ascent + s->pyth_b.descent) - (s->pyth_a.ascent + s->pyth_a.descent)) * m_pyth) * sz;
    ek_draw_latex_morph(e, &s->pyth_a, &s->pyth_b, (ek_vec2_t){ (STAGE_W - w) * 0.5f, 320.0f - h * 0.5f },
                       &(ek_latex_style_t){ .size = sz, .color = INK }, m_pyth, EK_MORPH_MATCH);
  } else if (t >= s2 && t < s3) {
    label = "EK_MORPH_MATCH — Quadratic Formula Derivation";
    f32 qsz = 66.0f;
    f32 w = (s->quad_a.width + (s->quad_b.width - s->quad_a.width) * m_quad) * qsz;
    f32 h = ((s->quad_a.ascent + s->quad_a.descent) + ((s->quad_b.ascent + s->quad_b.descent) - (s->quad_a.ascent + s->quad_a.descent)) * m_quad) * qsz;
    ek_draw_latex_morph(e, &s->quad_a, &s->quad_b, (ek_vec2_t){ (STAGE_W - w) * 0.5f, 320.0f - h * 0.5f },
                       &(ek_latex_style_t){ .size = qsz, .color = INK }, m_quad, EK_MORPH_MATCH);
  } else {
    label = "OpenType MATH Gallery — Stretchy integrals, display limits, matrices";
    draw_centered_math(e, &s->gauss,  (ek_vec2_t){ 340.0f, 250.0f }, 52.0f);
    draw_centered_math(e, &s->basel,  (ek_vec2_t){ 940.0f, 250.0f }, 52.0f);
    draw_centered_math(e, &s->matrix, (ek_vec2_t){ 640.0f, 440.0f }, 52.0f);
  }

  ek_vec2_t lm = ek_measure_text(e, sp_cstr_as_str(label), &(ek_text_style_t){ .size = 22.0f });
  ek_draw_text(e, label, (ek_vec2_t){ (STAGE_W - lm.x) * 0.5f, 560.0f }, 22.0f, EK_COLOR(0x9a, 0xa2, 0xb8, 255));
}

static void draw_tab_shape_text(ek_t *e, math_demo_t *s) {
  f32 cycle = 12.0f;
  f32 t = ek_fmodf(s->t, cycle);
  if (t < 0.0f) t += cycle;
  u32 seg = (u32)(t / 3.0f) % 4u;
  f32 local = ek_clampf((t - (f32)seg * 3.0f) / 1.8f, 0.0f, 1.0f);
  f32 et = ek_ease(EK_EASE_IN_OUT_CUBIC, local);

  const ek_morph_t *m = seg == 0 ? &s->m_star_text : seg == 1 ? &s->m_text_math : seg == 2 ? &s->m_math_circle : &s->m_circle_star;
  const ek_color_t cols[4] = { YELLOW, BLUE, PINK, GREEN };
  ek_color_t col = ek_tween_color(cols[seg], cols[(seg + 1u) % 4u], et);
  const char *titles[4] = {
    "2D Star  ->  \"ek math\" Text",
    "\"ek math\" Text  ->  e^{i\\pi} + 1 = 0 LaTeX Formula",
    "e^{i\\pi} + 1 = 0 LaTeX Formula  ->  2D Circle",
    "2D Circle  ->  2D Star",
  };

  ek_temp_t temp = ek_scratch_begin(NULL);
  ek_shape_t out = ek_shape_make(temp.arena, EK_MAX(ek_morph_capacity(m), 64u));
  ek_morph_shape(m, et, &out);
  // A plain fill (Slug, exact at any zoom): no outline pass, which zoomed in became a grey ring around every glyph.
  ek_draw_shape_pro(e, &out, (ek_vec2_t){0}, 1.0f, &(ek_shape_style_t){ .color = col });
  ek_temp_end(temp);

  ek_vec2_t lm = ek_measure_text(e, sp_cstr_as_str(titles[seg]), &(ek_text_style_t){ .size = 24.0f });
  ek_draw_text(e, titles[seg], (ek_vec2_t){ (STAGE_W - lm.x) * 0.5f, 560.0f }, 24.0f, EK_COLOR(0xb8, 0xc0, 0xd4, 255));
}

// A stage rect in window pixels (the 3D viewport isn't under the camera).
static ek_rect_t stage_to_window(const ek_camera2d_t *fit, ek_rect_t r) {
  return (ek_rect_t){ fit->offset.x + r.x * fit->zoom, fit->offset.y + r.y * fit->zoom, r.width * fit->zoom, r.height * fit->zoom };
}

static void draw_tab_mesh_2d(ek_t *e, math_demo_t *s, const ek_camera2d_t *fit) {
  f32 p = s->morph3d_t; // 0..2: 0..1 Torus -> 2D Star, 1..2 2D Star -> Extruded \pi
  bool second = p >= 1.0f;
  f32 local = second ? ek_clampf(p - 1.0f, 0.0f, 1.0f) : ek_clampf(p, 0.0f, 1.0f);
  f32 et = ek_ease(EK_EASE_IN_OUT_CUBIC, local);

  // Left half: live 3D lit PBR morphing mesh (Torus <-> 2D Star <-> 3D Extruded \pi).
  ek_rect_t vp3d = { 40.0f, 100.0f, 600.0f, 480.0f };
  EK_VIEW(e, .camera = fit) {
    ek_draw_rect_pro(e, vp3d, &(ek_shape_style_t){
      .color = EK_COLOR(0x18, 0x1b, 0x26, 255), .radius = 12.0f,
    });
  }
  ek_mat4_t model = ek_mat4_mul(ek_mat4_rotate((ek_vec3_t){ 0, 1, 0 }, s->t * 0.65f),
                                ek_mat4_rotate((ek_vec3_t){ 1, 0, 0 }, ek_sinf(s->t * 0.5f) * 0.35f));

  ek_scene3d_t sc = {
    .ambient_sky = EK_COLOR(0x60, 0x78, 0xa8, 255),
    .ambient_ground = EK_COLOR(0x24, 0x20, 0x2e, 255),
    .exposure = 1.1f,
  };
  EK_VIEW(e, .camera3d = &s->cam3d, .scene = &sc, .viewport = stage_to_window(fit, vp3d)) {
    ek_light_directional(e, (ek_vec3_t){ -0.5f, -0.8f, -0.6f }, EK_WHITE, 2.4f, false);
    ek_light_point(e, (ek_vec3_t){ 2.5f, 1.8f, 2.5f }, PINK, 8.0f, 10.0f);
    ek_color_t tint = second ? ek_tween_color(YELLOW, PINK, et) : ek_tween_color(BLUE, YELLOW, et);
    ek_mesh_t active = second ? s->morph_mesh_b : s->morph_mesh_a;
    if (active.v) ek_draw_mesh_pro(e, active, s->mat_3d, model, tint, 0);
  }

  // Right half: 3D Torus projected into a 2D ek_shape_t (ek_shape_from_mesh) morphing directly into 2D math!
  EK_VIEW(e, .camera = fit) {
  ek_rect_t vp2d = { 660.0f, 100.0f, 580.0f, 480.0f };
  ek_draw_rect_pro(e, vp2d, &(ek_shape_style_t){
    .color = EK_COLOR(0x18, 0x1b, 0x26, 255), .radius = 12.0f,
  });
  ek_temp_t temp = ek_scratch_begin(NULL);
  f32 aspect = vp2d.width / vp2d.height;
  ek_mat4_t mvp = ek_mat4_mul(ek_mat4_mul(ek_camera3d_projection(&s->cam3d, aspect), ek_camera3d_view(&s->cam3d)), model);
  ek_shape_t proj2d = ek_shape_from_mesh(temp.arena, &s->torus_data, mvp, vp2d);
  ek_shape_t target_math = ek_shape_from_math(e, temp.arena, sp_str_lit("\\pi r^2"), (ek_vec2_t){0},
                                              &(ek_latex_style_t){ .size = 110.0f });
  center_shape(&target_math, (ek_vec2_t){ vp2d.x + vp2d.width * 0.5f, vp2d.y + vp2d.height * 0.5f });
  f32 mt = 0.5f - 0.5f * ek_cosf(s->t * 1.1f);
  ek_draw_shape_morph(e, &proj2d, &target_math, mt, &(ek_shape_style_t){
    .color = ek_tween_color(BLUE, GREEN, mt),
  });
  ek_temp_end(temp);

  ek_draw_text(e, second ? "3D Mesh Morph: 2D Star -> Extruded \\pi" : "3D Mesh Morph: 3D Torus -> 2D Star",
               (ek_vec2_t){ 60.0f, 594.0f }, 18.0f, EK_COLOR(0xc0, 0xc8, 0xd8, 255));
  ek_draw_text(e, "3D Projection -> 2D Formula (ek_shape_from_mesh)",
               (ek_vec2_t){ 680.0f, 594.0f }, 18.0f, EK_COLOR(0xc0, 0xc8, 0xd8, 255));
  }
}

static void draw_tab_studio(ek_t *e, math_demo_t *s) {
  sp_str_t tex = sp_cstr_as_str(s->live_tex);
  ek_latex_style_t st = { .size = s->live_size, .color = INK };
  ek_vec2_t sz = ek_measure_math(e, tex, &st);
  ek_draw_rect_pro(e, (ek_rect_t){ 80.0f, 110.0f, 1120.0f, 270.0f }, &(ek_shape_style_t){
    .color = EK_COLOR(0x18, 0x1b, 0x26, 255), .radius = 12.0f,
  });
  ek_draw_latex_pro(e, tex, (ek_vec2_t){ 640.0f - sz.x * 0.5f, 245.0f - sz.y * 0.5f }, &st);
}

// The studio's presets.
static const struct { const char *label; const char *tex; } STUDIO_PRESETS[] = {
    { "Gaussian",   "f(x) = \\frac{1}{\\sigma\\sqrt{2\\pi}} e^{-\\frac{1}{2}\\left(\\frac{x-\\mu}{\\sigma}\\right)^2}" },
    { "Maxwell",    "\\nabla \\times \\mathbf{B} = \\mu_0 \\mathbf{J} + \\mu_0 \\varepsilon_0 \\frac{\\partial \\mathbf{E}}{\\partial t}" },
    { "Schrodinger","i\\hbar\\frac{\\partial}{\\partial t}\\Psi = \\left(-\\frac{\\hbar^2}{2m}\\nabla^2 + V\\right)\\Psi" },
    { "Cases",      "|x| = \\begin{cases} x & \\text{if } x \\ge 0 \\\\ -x & \\text{if } x < 0 \\end{cases}" },
    { "Binomial",   "(x+y)^n = \\sum_{k=0}^{n} \\binom{n}{k} x^{n-k} y^k" },
  };

void ek_game_frame(ek_t *e, void *state) {
  math_demo_t *s = state;
  f32 dt = ek_frame_dt(e);
  if (!s->paused) {
    s->t += dt;
    if (s->morph3d_auto) s->morph3d_t = 1.0f - ek_cosf(s->t * 0.7f); // 0..2 ping-pong
  }

  // Update dynamic 3D morph meshes BEFORE ek_draw_begin (outside GPU passes).
  if (s->tab == 2) {
    bool second = s->morph3d_t >= 1.0f;
    f32 local = second ? ek_clampf(s->morph3d_t - 1.0f, 0.0f, 1.0f) : ek_clampf(s->morph3d_t, 0.0f, 1.0f);
    f32 et = ek_ease(EK_EASE_IN_OUT_CUBIC, local);
    if (!second && s->morph_mesh_a.v) {
      ek_mesh_data_t d = ek_mesh_morph_eval(&s->mm_torus_star, et, s->tmp_pos_a, s->tmp_norm_a);
      ek_mesh_update(e, s->morph_mesh_a, &d);
    } else if (second && s->morph_mesh_b.v) {
      ek_mesh_data_t d = ek_mesh_morph_eval(&s->mm_star_pi, et, s->tmp_pos_b, s->tmp_norm_b);
      ek_mesh_update(e, s->morph_mesh_b, &d);
    }
  }

  ek_draw_begin(e);
  ek_clear(e, BG);
  // The UI exists between ek_draw_begin and ek_draw_end: keys first (the time moves next frame).
  ek_ui_t *ui = ek_ui(e);

  if (!ek_ui_wants_keyboard(ui)) {
    if (ek_key_pressed(e, EK_KEY_SPACE)) s->paused = !s->paused;
    if (ek_key_pressed(e, EK_KEY_H)) s->hide_ui = !s->hide_ui;
    if (ek_key_pressed(e, EK_KEY_1)) s->tab = 0;
    if (ek_key_pressed(e, EK_KEY_2)) s->tab = 1;
    if (ek_key_pressed(e, EK_KEY_3)) s->tab = 2;
    if (ek_key_pressed(e, EK_KEY_4)) s->tab = 3;
    if (ek_key_down(e, EK_KEY_LEFT))  s->t = EK_MAX(s->t - dt * 3.0f, 0.0f);
    if (ek_key_down(e, EK_KEY_RIGHT)) s->t += dt * 3.0f;
    if (ek_key_pressed(e, EK_KEY_HOME)) s->t = 0.0f;
    if (ek_key_pressed(e, EK_KEY_Z)) s->zoom = 1.0f, s->target = (ek_vec2_t){0};
    if (ek_key_pressed(e, EK_KEY_F9)) toggle_recording(e, s);
  }
  // Zoom about the mouse with the wheel, pan with the right or middle button (not over the UI, not in the 3D tab).
  if (s->zoom <= 0.0f) s->zoom = 1.0f;
  // The stage fitted to the window (centred, aspect kept), then the user's zoom on top.
  f32 sw = (f32)ek_screen_width(e), sh = (f32)ek_screen_height(e);
  f32 fz = EK_MAX(EK_MIN(sw / STAGE_W, sh / STAGE_H), 0.01f);
  ek_camera2d_t fit = { .offset = { (sw - STAGE_W * fz) * 0.5f, (sh - STAGE_H * fz) * 0.5f }, .zoom = fz };
  if (s->tab != 2 && !ek_ui_wants_mouse(ui)) {
    ek_vec2_t m = ek_mouse_pos(e);
    f32 wheel = ek_mouse_wheel(e).y;
    if (wheel != 0.0f) {
      f32 z0 = fz * s->zoom;
      ek_vec2_t at = { (m.x - fit.offset.x) / z0 + s->target.x, (m.y - fit.offset.y) / z0 + s->target.y }; // the stage point under the mouse
      s->zoom = ek_clampf(s->zoom * ek_exp2f(wheel * 0.25f), 0.25f, 64.0f);
      f32 z1 = fz * s->zoom;
      s->target = (ek_vec2_t){ at.x - (m.x - fit.offset.x) / z1, at.y - (m.y - fit.offset.y) / z1 };
    }
    if (ek_mouse_down(e, EK_MOUSE_RIGHT) || ek_mouse_down(e, EK_MOUSE_MIDDLE)) {
      ek_vec2_t d = ek_mouse_delta(e);
      s->target.x -= d.x / (fz * s->zoom);
      s->target.y -= d.y / (fz * s->zoom);
    }
  }

  ek_camera2d_t cam = { .offset = fit.offset, .target = s->target, .zoom = fz * s->zoom };
  if (s->tab == 2) {
    draw_tab_mesh_2d(e, s, &fit);
  } else {
    EK_VIEW(e, .camera = &cam) {
      switch (s->tab) {
        case 0: draw_tab_formulas(e, s); break;
        case 1: draw_tab_shape_text(e, s); break;
        default: draw_tab_studio(e, s); break;
      }
    }
  }

  if (!s->hide_ui) {
    // Top navigation bar: one row, or on a narrow window (UI units) short tab names with the controls below them.
    f32 ui_w = sw / ek_ui_scale(ui);
    bool narrow = ui_w < 960.0f;
    EK_UI_BOX(ui, "bar", .padding = EK_UI_PAD_XY(12, 8), .gap = 8, .direction = narrow ? EK_UI_COLUMN : EK_UI_ROW,
              .align_x = EK_UI_ALIGN_CENTER, .align_y = EK_UI_ALIGN_CENTER, .background = EK_COLOR(0x18, 0x1c, 0x28, 235), .radius = 8,
              .floating = { .kind = EK_UI_FLOAT_SCREEN, .self = EK_UI_CENTER_TOP, .to = EK_UI_CENTER_TOP, .offset = { 0, 14 } }) {
      const char *names[4] = { "1. Formula Morphs", "2. Shape <-> Text", "3. 3D Mesh <-> 2D", "4. LaTeX Studio" };
      const char *short_names[4] = { "1 Morphs", "2 Shape/Text", "3 Mesh/2D", "4 Studio" };
      EK_UI_BOX(ui, "tabs", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER) {
        for (u32 i = 0; i < 4u; i++) {
          sp_str_t name = sp_cstr_as_str(narrow ? short_names[i] : names[i]);
          ek_ui_signal_t sig = s->tab == i ? ek_ui_button_accent(ui, name) : ek_ui_button(ui, name);
          if (sig.clicked) s->tab = i;
        }
      }
      EK_UI_BOX(ui, "controls", .direction = EK_UI_ROW, .gap = 8, .align_y = EK_UI_ALIGN_CENTER) {
        if (ek_ui_button(ui, s->paused ? sp_str_lit("Play") : sp_str_lit("Pause")).clicked) s->paused = !s->paused;
        // Recording: H hides this bar while it records (the video is the window); F9 stops.
        ek_capture_stats_t cs = ek_capture_stats(e);
        char rec[48];
        sp_str_r rl = cs.active ? sp_fmt_buf(rec, sizeof(rec) - 1u, "Stop ({} s)", sp_fmt_uint((u64)cs.seconds))
                                : sp_fmt_buf(rec, sizeof(rec) - 1u, "Record (F9)");
        sp_str_t label = rl.err ? sp_str_lit("Record") : rl.value;
        if ((cs.active ? ek_ui_button_accent(ui, label) : ek_ui_button(ui, label)).clicked) toggle_recording(e, s);
        if (!cs.active && s->last_path[0]) ek_ui_text_weak(ui, sp_cstr_as_str(s->last_path));
      }
    }

    if (s->tab == 2) {
      EK_UI_BOX(ui, "m3d", .width = EK_UI_FIXED(460), .padding = EK_UI_PAD_XY(14, 10), .gap = 6,
                .direction = EK_UI_COLUMN, .background = EK_COLOR(0x18, 0x1c, 0x28, 235), .radius = 8,
                .floating = { .kind = EK_UI_FLOAT_SCREEN, .self = EK_UI_CENTER_BOTTOM, .to = EK_UI_CENTER_BOTTOM, .offset = { 0, -14 } }) {
        ek_ui_checkbox(ui, sp_str_lit("Auto-Animate 3D Morph"), &s->morph3d_auto);
        if (ek_ui_slider(ui, sp_str_lit("Torus -> 2D Star -> Extruded Pi"), &s->morph3d_t, 0.0f, 2.0f).changed) {
          s->morph3d_auto = false;
        }
      }
    }

    if (s->tab == 3) {
      EK_UI_BOX(ui, "studio", .width = EK_UI_FIXED(EK_MIN(760.0f, ui_w - 24.0f)), .padding = EK_UI_PAD_XY(14, 12), .gap = 8,
                .direction = EK_UI_COLUMN, .background = EK_COLOR(0x18, 0x1c, 0x28, 240), .radius = 10,
                .floating = { .kind = EK_UI_FLOAT_SCREEN, .self = EK_UI_CENTER_BOTTOM, .to = EK_UI_CENTER_BOTTOM, .offset = { 0, -16 } }) {
        ek_ui_text_weak(ui, sp_str_lit("Edit LaTeX below (renders live via Latin Modern Math + Slug; syntax errors show in red):"));
        ek_ui_text_field(ui, sp_str_lit("LaTeX"), s->live_tex, sizeof(s->live_tex));
        EK_UI_BOX(ui, "presets", .direction = EK_UI_ROW, .gap = 6, .align_y = EK_UI_ALIGN_CENTER) {
          for (u32 i = 0; i < EK_ARRAY_COUNT(STUDIO_PRESETS); i++) {
            if (ek_ui_button(ui, sp_cstr_as_str(STUDIO_PRESETS[i].label)).clicked) {
              u32 n = 0;
              while (STUDIO_PRESETS[i].tex[n] && n + 1u < sizeof(s->live_tex)) { s->live_tex[n] = STUDIO_PRESETS[i].tex[n]; n++; }
              s->live_tex[n] = 0;
            }
          }
        }
        EK_UI_BOX(ui, "inline_row", .direction = EK_UI_ROW, .gap = 12, .align_y = EK_UI_ALIGN_CENTER) {
          ek_ui_text_weak(ui, sp_str_lit("Inline ek_ui_latex widget:"));
          ek_ui_latex(ui, sp_str_lit("preview"), sp_cstr_as_str(s->live_tex), 24.0f, YELLOW);
        }
        ek_ui_slider(ui, sp_str_lit("Preview Size"), &s->live_size, 24.0f, 96.0f);
      }
    }
  }

  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
