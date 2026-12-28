// Sample 18: the 3D renderer.
//
// One of each shape on a floor, each in a different material (plastic, gold,
// chrome, glowing, glass, a double-sided triangle), lit by a sun that casts
// shadows, coloured point lights going round and a spot light, under a sky
// that lights it too (image-based lighting: reflections, ambient). A spiral of
// small cubes is drawn from ek_lane_assist across every lane: one instanced
// draw call however many lanes drew it. The mouse picks shapes (a ray against
// their bounds); the 2D HUD draws over the scene, and a dev UI panel (ek_ui's
// default skin) has the knobs: camera, exposure, the sun and its shadows, the
// sky (rebaked when its sun or colours change), the lights, the spiral's size,
// and the engine's numbers (ek_stats).
//
//   left drag   turn round (orbit)    right drag   pan    wheel   zoom
//   F           fly camera instead (hold right to look, WASD QE, shift faster)
//   1           shadows on/off        2   the spiral       3   debug lines
//   4           MSAA allowed / off    5   the sky (image-based lighting)
//   6           the spiral's size: 2k, 10k, 100k cubes
//   7           render scale: the quality's (dynamic on low and medium), 1, 0.75, 0.5
//   0           quality: auto, low, medium, high (ek_quality_t)
//   O           ambient occlusion on/off
//   V           a scan over the scene: our own 2D shader (scan.bento) reading the scene's depth (ek_scene_depth)
//   P           pause the animation   H   the panel        Esc quit
//
// Draws through ek.h only.
#include "ek.h"

#define SCENE_SPIRAL_PER_TASK 250u
#define SCENE_SPIRAL_MATS 16u
static const u32 scene_spiral_sizes[] = { 2000u, 10000u, 100000u };
static const char *const scene_spiral_names[] = { "2k", "10k", "100k" };
static const u32 scene_shadow_sizes[] = { 0u, 512u, 1024u, 2048u, 4096u };
static const char *const scene_shadow_names[] = { "Quality's", "512", "1024", "2048", "4096" };
static const char *const scene_quality_names[] = { "Auto", "Low", "Medium", "High" };
static const char *const scene_camera_names[] = { "Orbit", "Fly" };
static const u32 scene_light_counts[] = { 3u, 16u, 64u, 96u, 192u };
static const char *const scene_light_names[] = { "3", "16", "64", "96", "192" };
#define SCENE_SHAPES 8u

typedef struct {
  ek_mesh_t mesh;
  ek_material_t material;
  ek_vec3_t position;
  f32 spin; // radians a second about +Y
  const char *name;
} scene_shape_t;

typedef struct {
  ek_camera3d_t camera;
  u32 fly; // 0 orbit, 1 fly
  bool shadows, spiral, debug, msaa, sky, mipmaps, multi_mat, scan;
  f32 occlusion, occlusion_radius;
  ek_shader_t scan_shader;
  u32 spiral_size; // index into scene_spiral_sizes
  u32 light_preset; // index into scene_light_counts
  // The panel's knobs.
  bool panel, paused, points, spot;
  f64 time;                 // the animation's clock (stops while paused)
  f32 exposure, env_intensity, sky_blur, shadow_distance, point_intensity;
  f32 render_scale; // the 3D image against the window: below 1 on a GPU that can't keep up; 0: the quality's
  u32 quality;      // ek_quality_t
  f32 glass_roughness, glass_ior, glass_transmission;
  s32 cascades;     // 0: the quality's
  u32 shadow_size;          // index into scene_shadow_sizes
  f32 sun_azimuth, sun_elevation, sun_intensity; // degrees: round from +X towards +Z, up from the horizon
  ek_color_t sun_color, zenith, horizon, ground;
  bool sky_dirty;           // the sky's sun or colours changed: rebaked once the mouse is up
  ek_environment_t environment;
  ek_mesh_t floor, cube, bulb;
  ek_texture_t floor_tex_mip, floor_tex_nomip;
  ek_material_t floor_material, floor_material_nomip, spiral_material, bulb_material;
  ek_material_t spiral_materials[SCENE_SPIRAL_MATS];
  scene_shape_t shapes[SCENE_SHAPES];
  s32 picked; // shape under the mouse; -1: none
} scene_t;

// Where sunlight goes (ek_light_directional), from the panel's angles.
static ek_vec3_t scene_sun_direction(const scene_t *s) {
  f32 az = ek_radians(s->sun_azimuth), el = ek_radians(s->sun_elevation);
  return (ek_vec3_t){ -ek_cosf(el) * ek_cosf(az), -ek_sinf(el), -ek_cosf(el) * ek_sinf(az) };
}

// The sky, its sun disc where the directional light comes from. Lane 0,
// outside ek_draw_begin/end (a bake: about 40 ms on 19 lanes).
static void scene_bake_sky(ek_t *e, scene_t *s) {
  if (s->environment.v) ek_environment_unload(e, s->environment);
  s->environment = ek_environment_sky(e, &(ek_sky_t){ .sun_direction = scene_sun_direction(s), .sun_color = s->sun_color,
                                                      .zenith = s->zenith, .horizon = s->horizon, .ground = s->ground });
  s->sky_dirty = false;
}

static ek_mat4_t scene_shape_matrix(const scene_shape_t *s, f64 time) {
  ek_quat_t q = ek_quat_from_axis_angle((ek_vec3_t){ 0, 1, 0 }, (f32)(time * (f64)s->spin));
  return ek_transform_to_mat4((ek_transform_t){ s->position, q, { 1, 1, 1 } });
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 18 3d", .width = 1280, .height = 720, .resizable = true })) {
    return NULL;
  }
  scene_t *s = EK_PUSH(ek_arena(e), scene_t);
  s->camera = (ek_camera3d_t){ .position = { 7.5f, 5.5f, 9.5f }, .target = { 0, 0.8f, 0 }, .fov = 50.0f };
  s->shadows = s->spiral = s->debug = s->msaa = s->sky = s->mipmaps = true;
  s->render_scale = 0.0f; // the quality's
  s->panel = s->points = s->spot = true;
  s->exposure = s->env_intensity = 1.0f;
  s->occlusion_radius = 0.6f;
  s->scan_shader = ek_shader_load(e, "scan");
  s->glass_roughness = 0.04f;
  s->glass_ior = 1.5f;
  s->glass_transmission = 0.95f;
  s->shadow_distance = 40.0f;
  s->cascades = 0;    // the quality's
  s->shadow_size = 0; // the quality's
  s->point_intensity = 3.0f;
  s->sun_azimuth = 38.0f;
  s->sun_elevation = 60.0f;
  s->sun_intensity = 1.5f;
  s->sun_color = EK_COLOR(255, 244, 228, 255);
  s->zenith = EK_COLOR(78, 128, 205, 255); // ek_sky_t's clear day
  s->horizon = EK_COLOR(200, 214, 228, 255);
  s->ground = EK_COLOR(72, 66, 60, 255);
  scene_bake_sky(e, s);
  s->picked = -1;
  s->floor = ek_mesh_plane(e, 40.0f, 40.0f, 1, 1);
  s->cube = ek_mesh_cube(e, 1.0f, 1.0f, 1.0f);
  // Crisp tiled floor texture (with and without mipmaps to compare moire at grazing angles).
  {
    const u32 sz = 256u;
    u8 *px = EK_PUSH_ARRAY(ek_arena(e), u8, (u64)sz * sz * 4u);
    for (u32 y = 0; y < sz; y++) {
      for (u32 x = 0; x < sz; x++) {
        u32 tx = x / 16u, ty = y / 16u;
        bool checker = ((tx + ty) & 1u) != 0u;
        bool seam = (x % 16u) == 0u || (y % 16u) == 0u;
        u8 v = seam ? 96u : checker ? 132u : 112u;
        u64 o = ((u64)y * sz + x) * 4u;
        px[o + 0] = v; px[o + 1] = (u8)(v + 2u); px[o + 2] = (u8)(v + 6u); px[o + 3] = 255u;
      }
    }
    s->floor_tex_mip = ek_texture_create_pro(e, sz, sz, px, &(ek_texture_config_t){ .mipmaps = true, .wrap = EK_WRAP_REPEAT });
    s->floor_tex_nomip = ek_texture_create_pro(e, sz, sz, px, &(ek_texture_config_t){ .mipmaps = false, .wrap = EK_WRAP_REPEAT });
  }
  s->floor_material = ek_material_create(e, &(ek_material_config_t){ .texture = s->floor_tex_mip, .roughness = 0.85f });
  s->floor_material_nomip = ek_material_create(e, &(ek_material_config_t){ .texture = s->floor_tex_nomip, .roughness = 0.85f });
  s->spiral_material = ek_material_create(e, &(ek_material_config_t){ .roughness = 0.35f, .metallic = 0.2f });
  // 16 distinct textured materials for testing bindless 3D material batching.
  for (u32 m = 0; m < SCENE_SPIRAL_MATS; m++) {
    u8 tile[32 * 32 * 4];
    u8 r = (u8)(120u + (ek_hash_rand(11, m) % 135u));
    u8 g = (u8)(120u + (ek_hash_rand(12, m) % 135u));
    u8 b = (u8)(140u + (ek_hash_rand(13, m) % 115u));
    for (u32 y = 0; y < 32u; y++) {
      for (u32 x = 0; x < 32u; x++) {
        bool stripe = ((x + y) / 4u) & 1u;
        u32 o = (y * 32u + x) * 4u;
        tile[o + 0] = stripe ? r : (u8)(r * 3u / 4u);
        tile[o + 1] = stripe ? g : (u8)(g * 3u / 4u);
        tile[o + 2] = stripe ? b : (u8)(b * 3u / 4u);
        tile[o + 3] = 255u;
      }
    }
    ek_texture_t tex = ek_texture_create_pro(e, 32, 32, tile, &(ek_texture_config_t){ .mipmaps = true, .wrap = EK_WRAP_REPEAT });
    s->spiral_materials[m] = ek_material_create(e, &(ek_material_config_t){
      .texture = tex, .roughness = 0.2f + 0.04f * (f32)m, .metallic = (m & 1u) ? 0.6f : 0.1f });
  }
  // The lights' bulbs: unlit, tinted per light, and casting no shadow (a point light inside a shadow
  // caster is in its shadow on every side).
  s->bulb = ek_mesh_sphere(e, 0.08f, 12, 16);
  s->bulb_material = ek_material_create(e, &(ek_material_config_t){ .unlit = true });

  ek_material_t red = ek_material_create(e, &(ek_material_config_t){ .color = EK_COLOR(220, 40, 45, 255), .roughness = 0.4f });
  ek_material_t gold = ek_material_create(e, &(ek_material_config_t){ .color = EK_COLOR(255, 200, 90, 255), .metallic = 1.0f,
                                                                      .roughness = 0.3f });
  ek_material_t chrome = ek_material_create(e, &(ek_material_config_t){ .color = EK_COLOR(235, 235, 240, 255), .metallic = 1.0f,
                                                                        .roughness = 0.08f });
  ek_material_t glow = ek_material_create(e, &(ek_material_config_t){ .color = EK_COLOR(30, 30, 30, 255),
                                                                      .emissive = EK_COLOR(90, 200, 255, 255),
                                                                      .emissive_strength = 3.0f });
  ek_material_t glass = ek_material_create(e, &(ek_material_config_t){
    .color = EK_COLOR(225, 244, 255, 255), .roughness = s->glass_roughness,
    .transmission = s->glass_transmission, .ior = s->glass_ior, .thickness = 1.2f });
  ek_material_t green = ek_material_create(e, &(ek_material_config_t){ .color = EK_COLOR(60, 190, 90, 255), .roughness = 0.6f });
  ek_material_t purple = ek_material_create(e, &(ek_material_config_t){ .color = EK_COLOR(150, 90, 220, 255), .roughness = 0.5f,
                                                                        .metallic = 0.5f });
  ek_material_t sail = ek_material_create(e, &(ek_material_config_t){ .color = EK_COLOR(150, 160, 40, 255), .double_sided = true });

  scene_shape_t shapes[SCENE_SHAPES] = {
    { ek_mesh_cube(e, 1.4f, 1.4f, 1.4f), red, { -4.5f, 0.7f, -1.5f }, 0.5f, "cube (plastic)" },
    { ek_mesh_sphere(e, 0.9f, 32, 64), gold, { -1.5f, 0.9f, -1.5f }, 0.0f, "sphere (gold)" },
    { ek_mesh_torus(e, 0.75f, 0.28f, 48, 24), chrome, { 1.5f, 1.2f, -1.5f }, 0.8f, "torus (chrome)" },
    { ek_mesh_cylinder(e, 0.6f, 1.6f, 48), glow, { 4.5f, 0.8f, -1.5f }, 0.0f, "cylinder (glowing)" },
    { ek_mesh_cone(e, 0.8f, 1.8f, 48), green, { -4.5f, 0.9f, 2.0f }, 0.3f, "cone" },
    { ek_mesh_capsule(e, 0.5f, 1.0f, 12, 48), purple, { -1.5f, 1.0f, 2.0f }, 0.0f, "capsule (half metal)" },
    { ek_mesh_triangle(e, (ek_vec3_t){ -0.9f, 0, 0 }, (ek_vec3_t){ 0.9f, 0, 0 }, (ek_vec3_t){ 0, 1.8f, 0 }), sail,
      { 1.5f, 0.05f, 2.0f }, 0.6f, "triangle (two-sided)" },
    { ek_mesh_sphere(e, 0.9f, 32, 64), glass, { 4.5f, 0.9f, 2.0f }, 0.0f, "sphere (glass)" },
  };
  EK_MEM_COPY(s->shapes, shapes, sizeof(shapes));
  EK_LOG(EK_LOG_INFO, "3d", "drag to orbit, right drag to pan, wheel to zoom; F: fly camera; 1 shadows, 2 spiral, 3 debug, 4 MSAA, 5 sky, "
                            "6 spiral size, P pause, H panel");
  return s;
}

typedef struct {
  ek_t *e;
  const scene_t *s;
  f64 time;
  u32 count;
  f32 turns, size; // more cubes: more turns, smaller cubes
} scene_task_t;

// One assist item: a stretch of the spiral, on whichever lane takes it.
static void scene_spiral(void *ctx, u64 index) {
  const scene_task_t *task = ctx;
  for (u32 k = 0; k < SCENE_SPIRAL_PER_TASK; k++) {
    u32 i = (u32)index * SCENE_SPIRAL_PER_TASK + k;
    f32 t = (f32)i / (f32)task->count;
    f32 a = t * task->turns * 2.0f * EK_PI + (f32)task->time * 0.3f;
    f32 radius = 14.0f + 3.0f * t;
    ek_vec3_t p = { ek_cosf(a) * radius, 0.3f + t * 6.0f, ek_sinf(a) * radius };
    ek_quat_t q = ek_quat_from_euler((ek_vec3_t){ a * 2.0f, a, 0 });
    ek_mat4_t m = ek_transform_to_mat4((ek_transform_t){ p, q, { task->size, task->size, task->size } });
    // A colour per cube from ek_hash_rand: the same on any lane.
    ek_material_t mat = task->s->multi_mat ? task->s->spiral_materials[i % SCENE_SPIRAL_MATS] : task->s->spiral_material;
    ek_color_t c = task->s->multi_mat ? EK_WHITE
                                      : EK_COLOR((u8)(120 + ek_hash_rand(7, i) % 136), (u8)(120 + ek_hash_rand(8, i) % 136),
                                                 (u8)(160 + ek_hash_rand(9, i) % 96), 255);
    ek_draw_mesh_pro(task->e, task->s->cube, mat, m, c, 0);
  }
}

// The dev panel: the knobs, and the engine's numbers.
static void scene_panel(ek_t *e, ek_ui_t *ui, scene_t *s) {
  ek_stats_t st = ek_stats(e);
  ek_ui_labelf(ui, "{:.0} fps   game {:.2} ms   render {:.2} ms", sp_fmt_float((f64)ek_fps(e)), sp_fmt_float((f64)st.game_ms),
               sp_fmt_float((f64)st.render_ms));
  ek_ui_labelf(ui, "{} meshes, {} drawn, {} draw calls", sp_fmt_uint(st.meshes), sp_fmt_uint(st.meshes_drawn), sp_fmt_uint(st.draws3d));
  ek_ui_labelf(ui, "3D prepare {:.2} ms on {} lanes", sp_fmt_float((f64)st.prepare3d_ms), sp_fmt_uint(st.lanes));
  ek_ui_labelf(ui, "GPU {:.2} ms   3D at {:.0}%", sp_fmt_float((f64)st.gpu_ms), sp_fmt_float((f64)st.scale3d * 100.0));
  if (ek_ui_collapsing(ui, sp_str_lit("View"), true)) {
    EK_UI_FORM(ui, "view") {
      ek_ui_dropdown(ui, sp_str_lit("Camera"), scene_camera_names, 2, &s->fly);
      ek_ui_slider(ui, sp_str_lit("Field of view"), &s->camera.fov, 20.0f, 100.0f);
      ek_ui_slider(ui, sp_str_lit("Exposure"), &s->exposure, 0.25f, 4.0f);
      ek_ui_dropdown(ui, sp_str_lit("Quality"), scene_quality_names, (u32)EK_ARRAY_COUNT(scene_quality_names), &s->quality);
      EK_UI_FORM_ROW(ui, "MSAA (quality's)") ek_ui_checkbox(ui, sp_str_lit("##msaa"), &s->msaa);
      ek_ui_slider(ui, sp_str_lit("Occlusion"), &s->occlusion, 0.0f, 4.0f);
      ek_ui_slider(ui, sp_str_lit("Its radius"), &s->occlusion_radius, 0.1f, 3.0f);
      EK_UI_FORM_ROW(ui, "Depth scan") ek_ui_checkbox(ui, sp_str_lit("##scan"), &s->scan);
      EK_UI_FORM_ROW(ui, "Floor mipmaps") ek_ui_checkbox(ui, sp_str_lit("##mipmaps"), &s->mipmaps);
      bool dynamic = s->render_scale <= 0.0f;
      EK_UI_FORM_ROW(ui, "Quality's scale") {
        if (ek_ui_checkbox(ui, sp_str_lit("##dynamic"), &dynamic).changed) s->render_scale = dynamic ? 0.0f : 1.0f;
      }
      if (!dynamic) ek_ui_slider(ui, sp_str_lit("Render scale"), &s->render_scale, 0.25f, 1.0f);
      EK_UI_FORM_ROW(ui, "Debug lines") ek_ui_checkbox(ui, sp_str_lit("##debug"), &s->debug);
      EK_UI_FORM_ROW(ui, "Pause") ek_ui_checkbox(ui, sp_str_lit("##paused"), &s->paused);
      EK_UI_FORM_ROW(ui, "Spiral") {
        ek_ui_checkbox(ui, sp_str_lit("##spiral"), &s->spiral);
        ek_ui_dropdown(ui, sp_str_lit("##spiral_size"), scene_spiral_names, (u32)EK_ARRAY_COUNT(scene_spiral_names), &s->spiral_size);
      }
      EK_UI_FORM_ROW(ui, "16 materials") ek_ui_checkbox(ui, sp_str_lit("##multi_mat"), &s->multi_mat);
    }
  }
  if (ek_ui_collapsing(ui, sp_str_lit("Sun and shadows"), true)) {
    EK_UI_FORM(ui, "sun") {
      bool moved = ek_ui_slider(ui, sp_str_lit("Azimuth"), &s->sun_azimuth, 0.0f, 360.0f).changed;
      moved = ek_ui_slider(ui, sp_str_lit("Elevation"), &s->sun_elevation, 2.0f, 90.0f).changed || moved;
      EK_UI_FORM_ROW(ui, "Colour") moved = ek_ui_color(ui, sp_str_lit("##sun_color"), &s->sun_color).changed || moved;
      s->sky_dirty = s->sky_dirty || moved;
      ek_ui_slider(ui, sp_str_lit("Intensity"), &s->sun_intensity, 0.0f, 5.0f);
      EK_UI_FORM_ROW(ui, "Shadows") ek_ui_checkbox(ui, sp_str_lit("##shadows"), &s->shadows);
      ek_ui_drag_s32(ui, sp_str_lit("Cascades (0: quality's)"), &s->cascades, 0.05f, 0, 4);
      ek_ui_slider(ui, sp_str_lit("Distance"), &s->shadow_distance, 10.0f, 120.0f);
      ek_ui_dropdown(ui, sp_str_lit("Map size"), scene_shadow_names, (u32)EK_ARRAY_COUNT(scene_shadow_names), &s->shadow_size);
    }
  }
  if (ek_ui_collapsing(ui, sp_str_lit("Sky"), false)) {
    EK_UI_FORM(ui, "sky") {
      EK_UI_FORM_ROW(ui, "Sky and IBL") ek_ui_checkbox(ui, sp_str_lit("##sky"), &s->sky);
      ek_ui_slider(ui, sp_str_lit("Light"), &s->env_intensity, 0.0f, 3.0f);
      ek_ui_slider(ui, sp_str_lit("Blur"), &s->sky_blur, 0.0f, 1.0f);
      bool recolored = false;
      EK_UI_FORM_ROW(ui, "Zenith") recolored = ek_ui_color(ui, sp_str_lit("##zenith"), &s->zenith).changed;
      EK_UI_FORM_ROW(ui, "Horizon") recolored = ek_ui_color(ui, sp_str_lit("##horizon"), &s->horizon).changed || recolored;
      EK_UI_FORM_ROW(ui, "Ground") recolored = ek_ui_color(ui, sp_str_lit("##ground"), &s->ground).changed || recolored;
      s->sky_dirty = s->sky_dirty || recolored;
    }
    ek_ui_text_weak(ui, sp_str_lit("The sun and these colours rebake the sky when the mouse is let go."));
  }
  if (ek_ui_collapsing(ui, sp_str_lit("Lights"), false)) {
    EK_UI_FORM(ui, "lights") {
      EK_UI_FORM_ROW(ui, "Point lights") ek_ui_checkbox(ui, sp_str_lit("##points"), &s->points);
      ek_ui_dropdown(ui, sp_str_lit("Count"), scene_light_names, (u32)EK_ARRAY_COUNT(scene_light_names), &s->light_preset);
      ek_ui_slider(ui, sp_str_lit("Their intensity"), &s->point_intensity, 0.0f, 10.0f);
      EK_UI_FORM_ROW(ui, "Spot light") ek_ui_checkbox(ui, sp_str_lit("##spot"), &s->spot);
    }
  }
  if (ek_ui_collapsing(ui, sp_str_lit("Glass"), false)) {
    EK_UI_FORM(ui, "glass") {
      bool changed = ek_ui_slider(ui, sp_str_lit("Transmission"), &s->glass_transmission, 0.0f, 1.0f).changed;
      changed = ek_ui_slider(ui, sp_str_lit("Roughness"), &s->glass_roughness, 0.02f, 0.5f).changed || changed;
      changed = ek_ui_slider(ui, sp_str_lit("IOR"), &s->glass_ior, 1.0f, 2.4f).changed || changed;
      if (changed) {
        ek_material_update(e, s->shapes[7].material, &(ek_material_config_t){
          .color = EK_COLOR(225, 244, 255, 255), .roughness = s->glass_roughness,
          .transmission = s->glass_transmission, .ior = s->glass_ior, .thickness = 1.2f });
      }
    }
  }
}

void ek_game_frame(ek_t *e, void *state) {
  scene_t *s = state;
  // A new sky once the sun or the colours stop changing (a bake: outside drawing).
  if (s->sky_dirty && !ek_mouse_down(e, EK_MOUSE_LEFT)) scene_bake_sky(e, s);

  ek_draw_begin(e);
  ek_ui_t *ui = ek_ui(e);
  if (!ek_ui_wants_keyboard(ui)) {
    if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
    if (ek_key_pressed(e, EK_KEY_F)) s->fly ^= 1u;
    if (ek_key_pressed(e, EK_KEY_1)) s->shadows = !s->shadows;
    if (ek_key_pressed(e, EK_KEY_2)) s->spiral = !s->spiral;
    if (ek_key_pressed(e, EK_KEY_3)) s->debug = !s->debug;
    if (ek_key_pressed(e, EK_KEY_4)) s->msaa = !s->msaa;
    if (ek_key_pressed(e, EK_KEY_5)) s->sky = !s->sky;
    if (ek_key_pressed(e, EK_KEY_6)) s->spiral_size = (s->spiral_size + 1u) % (u32)EK_ARRAY_COUNT(scene_spiral_sizes);
    if (ek_key_pressed(e, EK_KEY_7)) {
      s->render_scale = s->render_scale <= 0.0f ? 1.0f : s->render_scale > 0.8f ? 0.75f : s->render_scale > 0.6f ? 0.5f : 0.0f;
    }
    if (ek_key_pressed(e, EK_KEY_0)) s->quality = (s->quality + 1u) % (u32)EK_ARRAY_COUNT(scene_quality_names);
    if (ek_key_pressed(e, EK_KEY_8)) s->multi_mat = !s->multi_mat;
    if (ek_key_pressed(e, EK_KEY_9)) s->light_preset = (s->light_preset + 1u) % (u32)EK_ARRAY_COUNT(scene_light_counts);
    if (ek_key_pressed(e, EK_KEY_O)) s->occlusion = s->occlusion > 0.0f ? 0.0f : 1.0f;
    if (ek_key_pressed(e, EK_KEY_V)) s->scan = !s->scan;
    if (ek_key_pressed(e, EK_KEY_P)) s->paused = !s->paused;
    if (ek_key_pressed(e, EK_KEY_H)) s->panel = !s->panel;
  }
  if (s->fly) ek_camera3d_fly(e, &s->camera, 6.0f);
  else ek_camera3d_orbit(e, &s->camera);
  if (!s->paused) s->time += (f64)ek_frame_dt(e);
  f64 time = s->time;

  // Picking: the mouse's ray against each shape's bounds where it stands
  // (not through the panel).
  s->picked = -1;
  if (!ek_ui_wants_mouse(ui)) {
    ek_ray_t ray = ek_camera3d_ray(e, &s->camera, ek_mouse_pos(e));
    f32 nearest = 1e30f;
    for (u32 i = 0; i < SCENE_SHAPES; i++) {
      ek_aabb_t b = ek_aabb_transform(ek_mesh_bounds(e, s->shapes[i].mesh), scene_shape_matrix(&s->shapes[i], time));
      ek_ray_hit_t hit = ek_ray_aabb(ray, b);
      if (hit.hit && hit.t < nearest) {
        nearest = hit.t;
        s->picked = (s32)i;
      }
    }
  }

  ek_clear(e, EK_COLOR(24, 26, 32, 255));
  ek_scene3d_t look = {
    .quality = (ek_quality_t)s->quality, .no_msaa = !s->msaa, .render_scale = s->render_scale, .exposure = s->exposure, .shadow_distance = s->shadow_distance, .shadow_cascades = (u32)s->cascades,
    .shadow_size = scene_shadow_sizes[s->shadow_size],
    .environment = s->sky ? s->environment : (ek_environment_t){0}, .environment_intensity = EK_MAX(s->env_intensity, 1e-3f),
    .sky = s->sky, .sky_blur = s->sky_blur,
    .occlusion = s->occlusion, .occlusion_radius = s->occlusion_radius, .depth = s->scan,
  };
  EK_VIEW(e, .camera3d = &s->camera, .scene = &look) {
    ek_light_directional(e, scene_sun_direction(s), s->sun_color, s->sun_intensity, s->shadows);
    u32 n_lights = s->points ? scene_light_counts[s->light_preset] : 0u;
    for (u32 i = 0; i < n_lights; i++) {
      ek_vec3_t p;
      ek_color_t c;
      f32 intensity = s->point_intensity, range = 7.0f;
      if (i < 3u) { // three main orbiting lights
        f32 a = (f32)time * 0.7f + (f32)i * 2.0944f;
        p = (ek_vec3_t){ ek_cosf(a) * 6.0f, 1.2f, ek_sinf(a) * 6.0f };
        c = i == 0 ? EK_COLOR(255, 80, 60, 255) : i == 1 ? EK_COLOR(60, 255, 120, 255) : EK_COLOR(80, 120, 255, 255);
      } else { // extra rings when testing > 64 lights
        u32 ring = (i - 3u) / 32u;
        f32 a = (f32)time * (0.35f + 0.1f * (f32)ring) + (f32)(i - 3u) * (2.0f * EK_PI / 32.0f);
        f32 radius = 4.0f + 3.0f * (f32)ring;
        p = (ek_vec3_t){ ek_cosf(a) * radius, 0.8f + 0.6f * (f32)(ring & 1u), ek_sinf(a) * radius };
        c = EK_COLOR((u8)(120u + ek_hash_rand(21, i) % 135u), (u8)(120u + ek_hash_rand(22, i) % 135u),
                     (u8)(120u + ek_hash_rand(23, i) % 135u), 255u);
        intensity *= 0.45f;
        range = 4.5f;
      }
      // The first casts shadows (six faces in the scene's shadow atlas).
      ek_light_pro(e, &(ek_light_t){ .kind = EK_LIGHT_POINT, .position = p, .color = c, .intensity = intensity, .range = range,
                                     .shadows = s->shadows && i == 0 });
      ek_draw_mesh_pro(e, s->bulb, s->bulb_material, ek_mat4_translate(p), c, EK_MESH_NO_SHADOW);
    }
    if (s->spot) {
      ek_light_pro(e, &(ek_light_t){ .kind = EK_LIGHT_SPOT, .position = { 0, 6, 6 }, .direction = { 0, -1, -0.9f },
                                     .color = EK_COLOR(255, 230, 180, 255), .intensity = 6.0f, .range = 20.0f, .angle = 40.0f,
                                     .shadows = s->shadows });
    }
    ek_draw_mesh(e, s->floor, s->mipmaps ? s->floor_material : s->floor_material_nomip, EK_MAT4_IDENTITY);
    for (u32 i = 0; i < SCENE_SHAPES; i++) {
      ek_draw_mesh(e, s->shapes[i].mesh, s->shapes[i].material, scene_shape_matrix(&s->shapes[i], time));
    }
    // Shapes in one call each, at the back.
    ek_draw_cube(e, (ek_vec3_t){ -3.0f, 0.4f, -5.0f }, (ek_vec3_t){ 0.8f, 0.8f, 0.8f }, EK_SKYBLUE);
    ek_draw_cylinder(e, (ek_vec3_t){ -1.0f, 0.0f, -5.0f }, (ek_vec3_t){ -1.0f, 1.2f, -5.0f }, 0.35f, EK_ORANGE);
    ek_draw_capsule(e, (ek_vec3_t){ 0.6f, 0.4f, -5.0f }, (ek_vec3_t){ 1.6f, 1.0f, -5.0f }, 0.3f, EK_MAGENTA);
    ek_draw_cone(e, (ek_vec3_t){ 3.0f, 0.0f, -5.0f }, (ek_vec3_t){ 3.0f, 1.3f, -5.0f }, 0.45f, EK_YELLOW);

    if (s->spiral) {
      u32 count = scene_spiral_sizes[s->spiral_size];
      f32 k = ek_sqrtf((f32)count / 2000.0f);
      scene_task_t task = { e, s, time, count, 7.0f * k, 0.3f / ek_sqrtf(k) };
      ek_lane_assist(scene_spiral, &task, count / SCENE_SPIRAL_PER_TASK);
    }
    if (s->debug) {
      ek_debug_grid(e, 41, 1.0f, EK_COLOR(255, 255, 255, 40));
      ek_debug_axes(e, ek_mat4_translate((ek_vec3_t){ 0, 0.01f, 0 }), 1.5f);
      ek_debug_arrow(e, (ek_vec3_t){ 0, 6, 6 }, (ek_vec3_t){ 0, 4.5f, 4.65f }, EK_COLOR(255, 230, 180, 255));
    }
    if (s->picked >= 0) {
      const scene_shape_t *p = &s->shapes[s->picked];
      ek_aabb_t b = ek_aabb_transform(ek_mesh_bounds(e, p->mesh), scene_shape_matrix(p, time));
      ek_debug_box(e, b, EK_YELLOW);
      ek_debug_line_pro(e, (ek_vec3_t){ ek_aabb_center(b).x, b.max.y, ek_aabb_center(b).z },
                        (ek_vec3_t){ ek_aabb_center(b).x, b.max.y + 0.8f, ek_aabb_center(b).z }, EK_YELLOW, 3.0f, true);
    }
  }

  // The scene's depth in a 2D shader: a ring that sweeps outwards.
  if (s->scan) {
    f32 reach = (f32)(time * 0.25 - (f64)(s64)(time * 0.25)) * 30.0f;
    EK_SHADER(e, s->scan_shader, &reach, sizeof(reach)) {
      ek_window_t w = ek_window(e);
      ek_texture_t depth = ek_scene_depth(e); // the 3D image's size, which the render scale changes
      ek_draw_texture_rect(e, depth, (ek_rect_t){ 0, 0, (f32)ek_texture_width(e, depth), (f32)ek_texture_height(e, depth) },
                           (ek_rect_t){ 0, 0, (f32)w.width, (f32)w.height }, EK_WHITE);
    }
  }

  // The HUD, over the scene: what the mouse points at; the panel has the rest.
  f32 h = (f32)ek_canvas_height(e);
  const char *picked = s->picked >= 0 ? s->shapes[s->picked].name : "(point at a shape)";
  ek_draw_text(e, picked, (ek_vec2_t){ 16, 14 }, 16, s->picked >= 0 ? EK_YELLOW : EK_GRAY);
  ek_draw_text(e, "drag: orbit   right drag: pan   wheel: zoom   F: fly   1-9: shadows, spiral, debug, MSAA, sky, size, scale, mats, lights   "
               "P: pause   H: panel", (ek_vec2_t){ 16, h - 30.0f }, 14, EK_COLOR(250, 55, 68, 255));
  if (s->panel) {
    f32 width = 330.0f, right = (f32)ek_window(e).width / ek_ui_scale(ui);
    EK_UI_WINDOW(ui, "Scene", .pos = { right - width - 12.0f, 12.0f }, .width = width, .resizable = true, .open = &s->panel,
                 .icon = EK_UI_ICON_CUBE) {
      scene_panel(e, ui, s);
    }
  }
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
