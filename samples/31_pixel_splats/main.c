// Sample 31: pixel-art splats. A low-poly island (assets/diorama/, made by
// make_diorama.py, cooked by the builder) becomes a cloud of small discs, one
// per cell of a grid on its surfaces (ek_splats_from_model), drawn back to
// front by the GPU into a small render target. A game shader (pixel_art.bento,
// ek_shader_load) then draws that target over the window in big pixels: each
// one snapped to a palette made from the cloud's own colours (median cut),
// with a Bayer dither and ink round the silhouette and along creases.
//
//   left drag   turn round    right drag   pan    wheel   zoom
//   M  the mesh instead of the splats    P  perspective / orthographic
//   E  the pixel-art pass on / off       T  turntable on / off
//   H  the panel                         Esc  quit
//
// Draws through ek.h only.
#include "ek.h"

#define DEMO_SPACING 0.07f
#define DEMO_MAX_COLORS 64u

// Must match pixel_art.bento's params.
typedef struct {
  f32 dither, outline, crease, colors;
  f32 palette[DEMO_MAX_COLORS][4]; // sRGB 0..1
} pixel_params_t;

typedef struct {
  u8 c[3];
} demo_rgb_t;

typedef struct {
  ek_model_t model;
  ek_splats_t splats;
  ek_shader_t pixel_art;
  ek_aabb_t bounds;
  ek_camera3d_t camera;
  ek_texture_t art; // the small target the scene draws into
  u32 art_w, art_h;
  // Settings (the panel's).
  s32 pixel;  // window pixels a target pixel covers
  s32 colors; // in the palette
  f32 dither, outline, crease, splat_scale, sun;
  s32 bands;
  bool effect, show_mesh, soft, turning, panel;
  f32 angle;
  // The palette: median cut over the splats' colours, lit and shaded.
  demo_rgb_t *samples;
  u32 sample_count;
  s32 palette_colors; // the palette below was made for this many
  pixel_params_t params;
} demo_t;

static const ek_vec3_t demo_sun = { -0.5f, -0.75f, -0.35f };

static void demo_frame(demo_t *s, ek_projection_t projection) {
  ek_vec3_t center = ek_aabb_center(s->bounds);
  f32 radius = 0.5f * ek_vec3_length(ek_vec3_sub(s->bounds.max, s->bounds.min));
  s->camera = (ek_camera3d_t){
    .position = { center.x + radius * 1.3f, center.y + radius * 1.0f, center.z + radius * 1.3f },
    .target = center,
    .fov = projection == EK_PROJECTION_ORTHOGRAPHIC ? radius * 1.5f : 40.0f,
    .projection = projection,
  };
}

// ---------------------------------------------------------------------------
// The palette: median cut. Boxes of colours split at the median of their
// widest channel until there are enough; each colour is its box's mean.

typedef struct {
  u32 first, count;
} demo_box_t;

static u32 demo_box_widest(const demo_rgb_t *c, demo_box_t b, u32 *range) {
  u8 lo[3] = { 255, 255, 255 }, hi[3] = { 0, 0, 0 };
  for (u32 i = b.first; i < b.first + b.count; i++) {
    for (u32 k = 0; k < 3; k++) {
      lo[k] = EK_MIN(lo[k], c[i].c[k]);
      hi[k] = EK_MAX(hi[k], c[i].c[k]);
    }
  }
  u32 axis = 0;
  for (u32 k = 1; k < 3; k++) {
    if (hi[k] - lo[k] > hi[axis] - lo[axis]) axis = k;
  }
  *range = (u32)(hi[axis] - lo[axis]);
  return axis;
}

static void demo_palette(demo_t *s) {
  u32 want = (u32)EK_CLAMP(s->colors, 2, (s32)DEMO_MAX_COLORS);
  demo_box_t boxes[DEMO_MAX_COLORS];
  u32 count = 1;
  boxes[0] = (demo_box_t){ 0, s->sample_count };
  demo_rgb_t *c = s->samples;
  while (count < want) {
    // The box with the widest channel splits.
    u32 pick = 0, best = 0, axis = 0;
    for (u32 b = 0; b < count; b++) {
      u32 range;
      u32 a = demo_box_widest(c, boxes[b], &range);
      if (boxes[b].count > 1 && range > best) {
        best = range;
        pick = b;
        axis = a;
      }
    }
    if (!best) break;
    // Its median along that channel, from a histogram; then the colours below it first.
    demo_box_t b = boxes[pick];
    u32 hist[256] = { 0 };
    for (u32 i = b.first; i < b.first + b.count; i++) hist[c[i].c[axis]]++;
    u32 half = b.count / 2u, seen = 0, median = 0;
    while (median < 255 && seen + hist[median] <= half) seen += hist[median++];
    if (seen == 0) seen += hist[median++]; // at least one colour on each side
    u32 at = b.first;
    for (u32 i = b.first; i < b.first + b.count; i++) {
      if (c[i].c[axis] < median) {
        demo_rgb_t t = c[i];
        c[i] = c[at];
        c[at] = t;
        at++;
      }
    }
    boxes[pick] = (demo_box_t){ b.first, at - b.first };
    boxes[count++] = (demo_box_t){ at, b.first + b.count - at };
  }
  for (u32 b = 0; b < count; b++) {
    f32 sum[3] = { 0 };
    for (u32 i = boxes[b].first; i < boxes[b].first + boxes[b].count; i++) {
      for (u32 k = 0; k < 3; k++) sum[k] += (f32)c[i].c[k];
    }
    for (u32 k = 0; k < 3; k++) s->params.palette[b][k] = sum[k] / ((f32)boxes[b].count * 255.0f);
    s->params.palette[b][3] = 1.0f;
  }
  s->params.colors = (f32)count;
  s->palette_colors = s->colors;
}

// ---------------------------------------------------------------------------

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .width = 1280, .height = 720, .title = "ek 31 pixel splats",
                                                       .resizable = true })) {
    return NULL;
  }
  demo_t *s = EK_PUSH(ek_arena(e), demo_t);
  *s = (demo_t){ .pixel = 4, .colors = 28, .dither = 0.4f, .outline = 1.0f, .crease = 0.18f, .splat_scale = 1.0f,
                 .sun = 1.6f, .bands = 4, .effect = true, .turning = true, .panel = true };
  const char *path = "data/31_pixel_splats/diorama/diorama.ekmodel";
  s->model = ek_model_load(e, path);
  s->bounds = s->model.v ? ek_model_bounds(e, s->model) : (ek_aabb_t){ { -1, -1, -1 }, { 1, 1, 1 } };
  demo_frame(s, EK_PROJECTION_ORTHOGRAPHIC);

  ek_splat_t *splats;
  u32 n = ek_splats_from_model(e, path, DEMO_SPACING, ek_arena(e), &splats);
  s->splats = ek_splats_create(e, splats, n);
  // The palette's colours: every splat's, in shadow, half lit and lit (what the light makes of them).
  static const f32 shades[3] = { 0.55f, 0.8f, 1.0f };
  s->samples = EK_PUSH_ARRAY(ek_arena(e), demo_rgb_t, (u64)n * 3u + 1u);
  for (u32 i = 0; i < n; i++) {
    for (u32 k = 0; k < 3; k++) {
      u8 *o = s->samples[s->sample_count++].c;
      o[0] = (u8)((f32)splats[i].color.r * shades[k]);
      o[1] = (u8)((f32)splats[i].color.g * shades[k]);
      o[2] = (u8)((f32)splats[i].color.b * shades[k]);
    }
  }
  if (s->sample_count) demo_palette(s);
  s->pixel_art = ek_shader_load(e, "pixel_art");
  return s;
}

static void demo_panel(ek_t *e, ek_ui_t *ui, demo_t *s) {
  ek_stats_t st = ek_stats(e);
  ek_ui_labelf(ui, "{:.0} fps   GPU {:.2} ms   render {:.2} ms", sp_fmt_float((f64)ek_fps(e)), sp_fmt_float((f64)st.gpu_ms),
               sp_fmt_float((f64)st.render_ms));
  ek_ui_labelf(ui, "{} splats, {} drawn", sp_fmt_uint(ek_splats_count(e, s->splats)), sp_fmt_uint(st.splats));
  ek_ui_labelf(ui, "{} x {} art pixels", sp_fmt_uint(s->art_w), sp_fmt_uint(s->art_h));
  EK_UI_FORM(ui, "pixels") {
    ek_ui_drag_s32(ui, sp_str_lit("Pixel size"), &s->pixel, 0.05f, 1, 8);
    EK_UI_FORM_ROW(ui, "Pixel-art pass") ek_ui_checkbox(ui, sp_str_lit("##effect"), &s->effect);
    ek_ui_drag_s32(ui, sp_str_lit("Palette colours"), &s->colors, 0.1f, 2, (s32)DEMO_MAX_COLORS);
    ek_ui_slider(ui, sp_str_lit("Dither"), &s->dither, 0.0f, 1.0f);
    ek_ui_slider(ui, sp_str_lit("Outline"), &s->outline, 0.0f, 1.0f);
    ek_ui_slider(ui, sp_str_lit("Creases"), &s->crease, 0.02f, 0.6f);
  }
  EK_UI_FORM(ui, "splats") {
    EK_UI_FORM_ROW(ui, "Mesh instead") ek_ui_checkbox(ui, sp_str_lit("##mesh"), &s->show_mesh);
    EK_UI_FORM_ROW(ui, "Soft splats") ek_ui_checkbox(ui, sp_str_lit("##soft"), &s->soft);
    ek_ui_slider(ui, sp_str_lit("Disc size"), &s->splat_scale, 0.5f, 2.0f);
    ek_ui_drag_s32(ui, sp_str_lit("Light steps (0: smooth)"), &s->bands, 0.05f, 0, 8);
    ek_ui_slider(ui, sp_str_lit("Sun"), &s->sun, 0.0f, 3.0f);
    EK_UI_FORM_ROW(ui, "Turntable") ek_ui_checkbox(ui, sp_str_lit("##turn"), &s->turning);
  }
}

void ek_game_frame(ek_t *e, void *state) {
  demo_t *s = state;
  // The small target: the window's size over the pixel size (made outside the draw).
  u32 cw = ek_canvas_width(e), ch = ek_canvas_height(e), px = (u32)EK_CLAMP(s->pixel, 1, 8);
  u32 w = EK_MAX(cw / px, 1u), h = EK_MAX(ch / px, 1u);
  if (w != s->art_w || h != s->art_h) {
    if (s->art.v) ek_texture_unload(e, s->art);
    s->art = ek_render_target_create(e, w, h);
    ek_texture_set_filter(e, s->art, EK_FILTER_NEAREST);
    s->art_w = w;
    s->art_h = h;
  }

  ek_draw_begin(e);
  ek_ui_t *ui = ek_ui(e);
  if (!ek_ui_wants_keyboard(ui)) {
    if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
    if (ek_key_pressed(e, EK_KEY_M)) s->show_mesh = !s->show_mesh;
    if (ek_key_pressed(e, EK_KEY_E)) s->effect = !s->effect;
    if (ek_key_pressed(e, EK_KEY_T)) s->turning = !s->turning;
    if (ek_key_pressed(e, EK_KEY_H)) s->panel = !s->panel;
    if (ek_key_pressed(e, EK_KEY_P)) {
      demo_frame(s, s->camera.projection == EK_PROJECTION_ORTHOGRAPHIC ? EK_PROJECTION_PERSPECTIVE : EK_PROJECTION_ORTHOGRAPHIC);
    }
  }
  if (!ek_ui_wants_mouse(ui)) ek_camera3d_orbit(e, &s->camera);
  if (s->turning) s->angle += 0.3f * ek_frame_dt(e);
  if (s->colors != s->palette_colors && s->sample_count) demo_palette(s);

  ek_vec3_t center = ek_aabb_center(s->bounds);
  ek_mat4_t turn = ek_mat4_mul(ek_mat4_translate(center), ek_mat4_mul(ek_mat4_rotate((ek_vec3_t){ 0, 1, 0 }, s->angle),
                                                                        ek_mat4_translate(ek_vec3_negate(center))));
  ek_clear(e, EK_COLOR(34, 38, 60, 255));
  ek_scene3d_t look = {
    .ambient_sky = EK_COLOR(150, 170, 210, 255),
    .ambient_ground = EK_COLOR(90, 80, 70, 255),
    .no_msaa = true,
    .render_scale = 1.0f,
  };
  // Cleared to nothing: the pixel-art pass inks where the island meets it.
  EK_VIEW(e, .target = s->art, .camera3d = &s->camera, .scene = &look, .clear = true) {
    ek_light_directional(e, demo_sun, EK_COLOR(255, 244, 224, 255), s->sun, false);
    if (s->show_mesh || !s->splats.v) {
      if (s->model.v) ek_draw_model(e, s->model, turn);
    } else {
      ek_draw_splats_pro(e, s->splats, turn, &(ek_splat_style_t){ .scale = s->splat_scale, .soft = s->soft,
                                                                  .bands = (u32)EK_MAX(s->bands, 0) });
    }
  }
  ek_rect_t src = { 0, 0, (f32)w, (f32)h }, dst = { 0, 0, (f32)(w * px), (f32)(h * px) };
  if (s->effect && s->pixel_art.v) {
    s->params.dither = s->dither;
    s->params.outline = s->outline;
    s->params.crease = s->crease;
    EK_SHADER(e, s->pixel_art, &s->params, (u32)(16u + (u32)s->params.colors * 16u)) {
      ek_draw_texture_rect(e, s->art, src, dst, EK_WHITE);
    }
  } else {
    ek_draw_texture_rect(e, s->art, src, dst, EK_WHITE);
  }

  ek_draw_text(e, s->pixel_art.v ? "drag: orbit   M: mesh   E: pixel-art pass   P: projection   T: turntable   H: panel   Esc: quit"
                                 : "pixel_art shader didn't load: see the log",
               (ek_vec2_t){ 12, (f32)ch - 26.0f }, 14, EK_COLOR(170, 176, 196, 255));
  if (s->panel) {
    f32 width = 320.0f, right = (f32)ek_window(e).width / ek_ui_scale(ui);
    EK_UI_WINDOW(ui, "Pixel splats", .pos = { right - width - 12.0f, 12.0f }, .width = width, .open = &s->panel) {
      demo_panel(e, ui, s);
    }
  }
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  demo_t *s = state;
  if (s->pixel_art.v) ek_shader_unload(e, s->pixel_art);
  if (s->splats.v) ek_splats_destroy(e, s->splats);
  if (s->model.v) ek_model_unload(e, s->model);
}
