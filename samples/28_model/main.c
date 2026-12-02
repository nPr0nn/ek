// Sample 28: a 3D model. A glTF scene (assets/flight_helmet/, cooked into
// data/28_model/flight_helmet/flight_helmet.ekmodel by the builder) is loaded
// from packaged data and drawn in one call:
// every mesh with its glTF material (base colour, normal, occlusion,
// roughness and metal maps; the lenses see-through), lit by a sun that casts
// shadows and by a sky (image-based lighting), on a turntable.
//
// The model is Khronos' Flight Helmet sample (Gary Hsu, CC0 1.0), its
// textures made 1024 pixels wide (data/CREDITS.txt).
//
//   left drag   turn round    right drag   pan    wheel   zoom
//   T           turntable on/off      S   shadows      B   the sky behind
//   F           frame the model again                  Esc quit
//
// Draws through ek.h only.
#include "ek.h"

typedef struct {
  ek_model_t model;
  ek_aabb_t bounds;
  ek_camera3d_t camera;
  ek_environment_t sky;
  ek_mesh_t floor;
  ek_material_t floor_material;
  f32 angle; // the turntable's, radians
  bool turning, shadows, show_sky;
} viewer_t;

static const ek_vec3_t viewer_sun = { -0.45f, -0.8f, -0.4f }; // where sunlight goes

// The camera a little above the model, far enough to see all of it.
static void viewer_frame(viewer_t *s) {
  ek_vec3_t center = ek_aabb_center(s->bounds);
  f32 radius = 0.5f * ek_vec3_length(ek_vec3_sub(s->bounds.max, s->bounds.min));
  if (radius <= 0.0f) radius = 1.0f;
  s->camera = (ek_camera3d_t){
    .position = { center.x + radius * 1.1f, center.y + radius * 0.45f, center.z + radius * 2.7f },
    .target = center,
    .fov = 40.0f,
    .z_near = radius * 0.01f,
  };
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .width = 1280, .height = 720, .title = "ek 28 model", .resizable = true })) {
    return NULL;
  }
  viewer_t *s = EK_PUSH(ek_arena(e), viewer_t);
  s->turning = true;
  s->shadows = true;
  s->show_sky = true;
  s->model = ek_model_load(e, "data/28_model/flight_helmet/flight_helmet.ekmodel");
  s->bounds = s->model.v ? ek_model_bounds(e, s->model) : (ek_aabb_t){ { -0.5f, 0, -0.5f }, { 0.5f, 1, 0.5f } };
  viewer_frame(s);
  s->sky = ek_environment_sky(e, &(ek_sky_t){ .sun_direction = viewer_sun });
  // A round floor under it, a few times as wide.
  f32 width = ek_vec3_length(ek_vec3_sub(s->bounds.max, s->bounds.min));
  s->floor = ek_mesh_disk(e, width * 1.5f, 64);
  s->floor_material = ek_material_create(e, &(ek_material_config_t){ .color = EK_COLOR(70, 72, 78, 255), .roughness = 0.8f });
  return s;
}

void ek_game_frame(ek_t *e, void *state) {
  viewer_t *s = state;
  if (ek_key_pressed(e, EK_KEY_T)) s->turning = !s->turning;
  if (ek_key_pressed(e, EK_KEY_S)) s->shadows = !s->shadows;
  if (ek_key_pressed(e, EK_KEY_B)) s->show_sky = !s->show_sky;
  if (ek_key_pressed(e, EK_KEY_F)) viewer_frame(s);
  if (s->turning) s->angle += 0.35f * ek_frame_dt(e);
  ek_camera3d_orbit(e, &s->camera);

  // Turned about its own centre, standing on the floor.
  ek_vec3_t center = ek_aabb_center(s->bounds);
  ek_mat4_t turn = ek_mat4_mul(ek_mat4_translate(center),
                               ek_mat4_mul(ek_mat4_rotate((ek_vec3_t){ 0, 1, 0 }, s->angle),
                                           ek_mat4_translate((ek_vec3_t){ -center.x, -center.y, -center.z })));

  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(24, 26, 32, 255));
  ek_scene3d_t look = {
    .environment = s->sky,
    .sky = s->show_sky,
    .sky_blur = 0.6f,
    .shadow_distance = 4.0f * ek_vec3_length(ek_vec3_sub(s->bounds.max, s->bounds.min)),
  };
  EK_VIEW(e, .camera3d = &s->camera, .scene = &look) {
    ek_light_directional(e, viewer_sun, EK_WHITE, 3.0f, s->shadows);
    ek_draw_mesh(e, s->floor, s->floor_material, ek_mat4_translate((ek_vec3_t){ center.x, s->bounds.min.y, center.z }));
    if (s->model.v) ek_draw_model(e, s->model, turn);
  }

  f32 h = (f32)ek_canvas_height(e);
  ek_draw_text(e, s->model.v ? "Flight Helmet (Khronos glTF sample, CC0)" : "the model didn't load: see the log",
               (ek_vec2_t){ 16, 14 }, 16, s->model.v ? EK_WHITE : EK_RED);
  ek_draw_text(e, "drag: orbit   right drag: pan   wheel: zoom   T: turntable   S: shadows   B: sky   F: frame   Esc: quit",
               (ek_vec2_t){ 16, h - 30.0f }, 14, EK_COLOR(150, 155, 168, 255));
  ek_draw_end(e);
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  viewer_t *s = state;
  if (s->model.v) ek_model_unload(e, s->model);
}
