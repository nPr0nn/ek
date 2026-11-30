// Sample 08: sprites. A 320x180 canvas (virtual resolution), scaled into the
// window by whole steps with nearest filtering and letterboxed. On it, a
// world seen through a camera that follows the player:
//
//   - a ground of one repeating tile (one draw: wrap = repeat)
//   - a crowd of animated creatures from a sprite sheet, flipped to face the
//     way they walk, sorted by their feet (depth = y) so nearer ones overlap
//     farther ones; recorded on every lane, the same picture on any count
//   - a spinning statue (ek_draw_texture_pro), dusk (multiply), lights (add)
//   - a minimap: the world drawn again into a render target, shown in a
//     corner; a clipped panel of scrolling bars; the tile under the mouse
//   - a crosshair at window pixels, over the canvas (a screen view)
//   - labels on the canvas in the built-in pixel font, help and numbers in
//     the window's own pixels
//
// WASD or arrows walk; 1, 2, 3 pick integer, fit or stretch scaling; Esc quits.
// Like 05 it uses ek.h only.
#include "ek.h"

#define SPRITES_CANVAS_W 320u
#define SPRITES_CANVAS_H 180u
#define SPRITES_WORLD_W 640.0f
#define SPRITES_WORLD_H 400.0f
#define SPRITES_CROWD 600u
#define SPRITES_PER_TASK 100u
#define SPRITES_MAP_W 80u
#define SPRITES_MAP_H 50u

typedef struct {
  ek_texture_t sheet, light, tile, map;
  ek_vec2_t player;
  bool player_left;
  f32 time;
  ek_camera2d_t camera;
  const char *scale; // the canvas's scaling, for the help line
} sprites_t;

typedef struct {
  ek_t *e;
  const sprites_t *s;
} sprites_task_t;

// Creature i at time t: wanders around a home point.
static ek_vec2_t sprites_creature(u64 i, f32 t, bool *left) {
  f32 hx = 24.0f + ek_hash_rand_f32(8, i * 4u) * (SPRITES_WORLD_W - 48.0f);
  f32 hy = 24.0f + ek_hash_rand_f32(8, i * 4u + 1u) * (SPRITES_WORLD_H - 48.0f);
  f32 speed = 0.3f + ek_hash_rand_f32(8, i * 4u + 2u);
  f32 phase = ek_hash_rand_f32(8, i * 4u + 3u) * 2.0f * EK_PI;
  f32 a = t * speed + phase;
  *left = ek_sinf(a) > 0.0f; // the sign of d/dt cos(a)
  return (ek_vec2_t){ hx + ek_cosf(a) * 20.0f, hy + ek_sinf(a * 0.7f) * 8.0f };
}

// A creature's frame of the sheet, its feet at p.
static void sprites_draw_creature(ek_t *e, ek_texture_t sheet, ek_vec2_t p, u32 frame, bool left, ek_color_t tint) {
  f32 w = left ? -16.0f : 16.0f; // a negative width flips
  ek_draw_depth(e, p.y);
  ek_draw_texture_rect(e, sheet, (ek_rect_t){ (f32)(frame % 4u) * 16.0f, 0, w, 16 },
                       (ek_rect_t){ ek_floorf(p.x) - 8.0f, ek_floorf(p.y) - 16.0f, 16, 16 }, tint);
}

static void sprites_crowd(void *ctx, u64 block) {
  sprites_task_t *task = ctx;
  for (u64 i = block * SPRITES_PER_TASK; i < (block + 1u) * SPRITES_PER_TASK; i++) {
    bool left;
    ek_vec2_t p = sprites_creature(i, task->s->time, &left);
    u32 frame = (u32)(task->s->time * 8.0f) + (u32)i;
    sprites_draw_creature(task->e, task->s->sheet, p, frame, left, EK_WHITE);
  }
}

static ek_texture_t sprites_load(ek_t *e, const char *path, ek_filter_t filter, ek_wrap_t wrap) {
  ek_texture_t t = ek_texture_load(e, path);
  ek_texture_set_filter(e, t, filter);
  ek_texture_set_wrap(e, t, wrap);
  return t;
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){
        .title = "ek 08 sprites",
        .width = 1280,
        .height = 720,
        .resizable = true,
        .canvas_width = SPRITES_CANVAS_W,
        .canvas_height = SPRITES_CANVAS_H,
        .canvas_bars = EK_COLOR(12, 12, 16, 255),
      })) {
    return NULL;
  }
  sprites_t *s = EK_PUSH(ek_arena(e), sprites_t);
  s->sheet = sprites_load(e, "data/08_sprites/sprites.png", EK_FILTER_NEAREST, EK_WRAP_CLAMP);
  s->light = sprites_load(e, "data/08_sprites/light.png", EK_FILTER_LINEAR, EK_WRAP_CLAMP);
  s->tile = sprites_load(e, "data/08_sprites/tile.png", EK_FILTER_NEAREST, EK_WRAP_REPEAT);
  s->map = ek_render_target_create(e, SPRITES_MAP_W, SPRITES_MAP_H);
  if (!s->sheet.v || !s->light.v || !s->tile.v || !s->map.v) return NULL;
  s->player = (ek_vec2_t){ SPRITES_WORLD_W * 0.5f, SPRITES_WORLD_H * 0.5f };
  return s;
}

// The world under a camera: ground, crowd, player, statue, dusk, lights.
static void sprites_world(ek_t *e, sprites_t *s) {
  EK_LAYER(e, -1) {
    ek_draw_texture_rect(e, s->tile, (ek_rect_t){ 0, 0, SPRITES_WORLD_W, SPRITES_WORLD_H },
                         (ek_rect_t){ 0, 0, SPRITES_WORLD_W, SPRITES_WORLD_H }, EK_WHITE);
  }

  // Layer 0, by depth: the crowd on every lane, the player and the statue here.
  sprites_task_t task = { e, s };
  ek_lane_assist(sprites_crowd, &task, SPRITES_CROWD / SPRITES_PER_TASK);
  sprites_draw_creature(e, s->sheet, s->player, (u32)(s->time * 10.0f), s->player_left, EK_COLOR(255, 210, 90, 255));
  ek_vec2_t statue = { SPRITES_WORLD_W * 0.5f, SPRITES_WORLD_H * 0.5f - 40.0f };
  ek_draw_depth(e, statue.y);
  ek_draw_texture_pro(e, s->sheet, (ek_rect_t){ 0, 0, 16, 16 }, (ek_rect_t){ statue.x, statue.y - 16.0f, 32, 32 },
                      (ek_vec2_t){ 16, 16 }, s->time * 90.0f, EK_COLOR(180, 180, 255, 255));

  // Layer 1: dusk darkens everything below, then lights brighten it.
  EK_LAYER(e, 1) {
    ek_draw_depth(e, 0);
    EK_BLEND(e, EK_BLEND_MULTIPLY) {
      ek_draw_rect(e, (ek_rect_t){ 0, 0, SPRITES_WORLD_W, SPRITES_WORLD_H }, EK_COLOR(110, 110, 160, 255));
    }
    EK_BLEND(e, EK_BLEND_ADD) {
      for (u32 i = 0; i < 12; i++) {
        u32 col = i % 4u, row = i / 4u;
        f32 x = 40.0f + (f32)col * 180.0f, y = 50.0f + (f32)row * 150.0f;
        f32 r = 40.0f + 6.0f * ek_sinf(s->time * 3.0f + (f32)i);
        ek_draw_texture_rect(e, s->light, (ek_rect_t){ 0, 0, 64, 64 }, (ek_rect_t){ x - r, y - r, 2 * r, 2 * r },
                             EK_COLOR(255, 160, 80, 140));
      }
      ek_draw_texture_rect(e, s->light, (ek_rect_t){ 0, 0, 64, 64 },
                           (ek_rect_t){ s->player.x - 32, s->player.y - 40, 64, 64 }, EK_COLOR(255, 240, 200, 120));
    }
  }
  ek_draw_depth(e, 0);
}

void ek_game_frame(ek_t *e, void *state) {
  sprites_t *s = state;
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
  if (!s->scale) s->scale = "integer";
  if (ek_key_pressed(e, EK_KEY_1)) { ek_canvas_set(e, SPRITES_CANVAS_W, SPRITES_CANVAS_H, EK_CANVAS_INTEGER); s->scale = "integer"; }
  if (ek_key_pressed(e, EK_KEY_2)) { ek_canvas_set(e, SPRITES_CANVAS_W, SPRITES_CANVAS_H, EK_CANVAS_FIT); s->scale = "fit"; }
  if (ek_key_pressed(e, EK_KEY_3)) { ek_canvas_set(e, SPRITES_CANVAS_W, SPRITES_CANVAS_H, EK_CANVAS_STRETCH); s->scale = "stretch"; }
  f32 dt = ek_frame_dt(e);
  s->time += dt;

  ek_vec2_t move = {0};
  if (ek_key_down(e, EK_KEY_A) || ek_key_down(e, EK_KEY_LEFT)) move.x -= 1.0f;
  if (ek_key_down(e, EK_KEY_D) || ek_key_down(e, EK_KEY_RIGHT)) move.x += 1.0f;
  if (ek_key_down(e, EK_KEY_W) || ek_key_down(e, EK_KEY_UP)) move.y -= 1.0f;
  if (ek_key_down(e, EK_KEY_S) || ek_key_down(e, EK_KEY_DOWN)) move.y += 1.0f;
  if (move.x != 0.0f) s->player_left = move.x < 0.0f;
  s->player.x = EK_CLAMP(s->player.x + move.x * 70.0f * dt, 8.0f, SPRITES_WORLD_W - 8.0f);
  s->player.y = EK_CLAMP(s->player.y + move.y * 70.0f * dt, 16.0f, SPRITES_WORLD_H);

  // The camera follows the player, kept inside the world, on whole pixels.
  f32 cw = (f32)ek_canvas_width(e), ch = (f32)ek_canvas_height(e);
  s->camera = (ek_camera2d_t){
    .offset = { cw * 0.5f, ch * 0.5f },
    .target = { ek_floorf(EK_CLAMP(s->player.x, cw * 0.5f, SPRITES_WORLD_W - cw * 0.5f)),
                ek_floorf(EK_CLAMP(s->player.y - 8.0f, ch * 0.5f, SPRITES_WORLD_H - ch * 0.5f)) },
    .zoom = 1.0f,
  };

  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(20, 24, 30, 255));

  EK_CAMERA(e, &s->camera) {
    sprites_world(e, s);

    // The tile under the mouse: canvas pixels, through the camera, to the world.
    ek_vec2_t world = ek_camera2d_to_world(&s->camera, ek_mouse_pos(e));
    f32 tx = ek_floorf(world.x / 16.0f) * 16.0f, ty = ek_floorf(world.y / 16.0f) * 16.0f;
    // A name over the player, in canvas pixels like everything here.
    ek_text_style_t tag = { .font = ek_font_builtin(e, EK_FONT_PIXEL), .size = 8, .color = EK_COLOR(255, 230, 150, 255) };
    ek_vec2_t tag_size = ek_measure_text(e, sp_str_lit("you"), &tag);
    EK_LAYER(e, 3) {
      ek_draw_text_pro(e, sp_str_lit("you"), (ek_vec2_t){ ek_floorf(s->player.x - tag_size.x * 0.5f), s->player.y - 30.0f }, &tag);
    }
    EK_LAYER(e, 2) {
      ek_color_t c = EK_COLOR(255, 255, 255, 160);
      ek_draw_rect(e, (ek_rect_t){ tx, ty, 16, 1 }, c);
      ek_draw_rect(e, (ek_rect_t){ tx, ty + 15, 16, 1 }, c);
      ek_draw_rect(e, (ek_rect_t){ tx, ty + 1, 1, 14 }, c);
      ek_draw_rect(e, (ek_rect_t){ tx + 15, ty + 1, 1, 14 }, c);
    }
  }

  // The minimap: the ground and everyone as dots, into its own texture.
  ek_camera2d_t map_camera = { .zoom = (f32)SPRITES_MAP_W / SPRITES_WORLD_W };
  EK_VIEW(e, .target = s->map, .camera = &map_camera, .clear = true, .clear_color = EK_COLOR(0, 0, 0, 255)) {
    ek_draw_texture_rect(e, s->tile, (ek_rect_t){ 0, 0, SPRITES_WORLD_W, SPRITES_WORLD_H },
                         (ek_rect_t){ 0, 0, SPRITES_WORLD_W, SPRITES_WORLD_H }, EK_COLOR(160, 160, 160, 255));
    for (u64 i = 0; i < SPRITES_CROWD; i++) {
      bool left;
      ek_vec2_t p = sprites_creature(i, s->time, &left);
      ek_draw_rect(e, (ek_rect_t){ p.x - 4, p.y - 8, 8, 8 }, EK_COLOR(90, 200, 110, 255));
    }
    ek_draw_rect(e, (ek_rect_t){ s->player.x - 8, s->player.y - 16, 16, 16 }, EK_COLOR(255, 210, 90, 255));
  }

  // The HUD, at canvas pixels: the minimap, a clipped panel.
  EK_LAYER(e, 10) {
    f32 mx = cw - (f32)SPRITES_MAP_W - 4.0f;
    ek_draw_rect(e, (ek_rect_t){ mx - 1, 3, (f32)SPRITES_MAP_W + 2, (f32)SPRITES_MAP_H + 2 }, EK_COLOR(0, 0, 0, 200));
    ek_draw_texture(e, s->map, (ek_vec2_t){ mx, 4 }, EK_WHITE);

    ek_draw_text_pro(e, sp_str_lit("MAP"), (ek_vec2_t){ mx, (f32)SPRITES_MAP_H + 7.0f },
                    &(ek_text_style_t){ .font = ek_font_builtin(e, EK_FONT_PIXEL), .size = 8, .color = EK_LIGHTGRAY });
    ek_rect_t panel = { 4, ch - 30, 96, 26 };
    ek_draw_rect(e, panel, EK_COLOR(0, 0, 0, 160));
    EK_CLIP(e, panel) {
      for (u32 i = 0; i < 8; i++) {
        f32 y = panel.y + 2.0f + ek_floorf(ek_fmodf(s->time * 10.0f + (f32)i * 6.0f, 48.0f)) - 10.0f;
        f32 w = 20.0f + (f32)((i * 37u) % 60u);
        ek_draw_rect(e, (ek_rect_t){ panel.x + 3, y, w, 3 }, EK_COLOR(120, 200, 255, 220));
      }
    }
  }

  // At window pixels, over the canvas and its bars: a crosshair at the mouse.
  EK_VIEW(e, .screen = true) {
    ek_vec2_t m = ek_mouse_screen(e);
    ek_draw_rect(e, (ek_rect_t){ m.x - 10, m.y - 1, 20, 2 }, EK_WHITE);
    ek_draw_rect(e, (ek_rect_t){ m.x - 1, m.y - 10, 2, 20 }, EK_WHITE);
    // Help and numbers, in the window's pixels (crisp at any canvas scale).
    ek_draw_rect(e, (ek_rect_t){ 6, 4, 476, 44 }, EK_COLOR(0, 0, 0, 170));
    ek_draw_textf(e, (ek_vec2_t){ 12, 8 }, 15, EK_COLOR(235, 235, 240, 255),
                  "canvas {}x{}, {} scaling (1 2 3)   WASD walk   Esc quits", sp_fmt_uint(SPRITES_CANVAS_W),
                  sp_fmt_uint(SPRITES_CANVAS_H), sp_fmt_cstr(s->scale));
    // Not the lane count: replays must give the same picture on any (tests/automation).
    ek_draw_textf(e, (ek_vec2_t){ 12, 28 }, 13, EK_COLOR(170, 175, 185, 255), "{} creatures, recorded on every lane, {:.0} fps",
                  sp_fmt_uint(SPRITES_CROWD), sp_fmt_float((f64)ek_fps(e)));
  }
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  sprites_t *s = state;
  if (!s) return;
  ek_texture_unload(e, s->sheet);
  ek_texture_unload(e, s->light);
  ek_texture_unload(e, s->tile);
  ek_texture_unload(e, s->map);
}
