// Sample 35: the parts most 2D games write again, from ek.h. A small cave to run
// about in: actions bound to keys, pads and the wheel, and bound again while
// it runs (Tab; they are kept in a save); a tile map whose edges pick
// themselves (47-piece autotiling), drawn where the camera looks, and walked
// on, with ledges to jump up through; a sprite sheet's clips, whose footsteps
// come from the frames that show them; dust, sparks and a flame from particle
// emitters; a trail behind the player; and a humming crystal that is louder
// and further to one side as you move.
//
//   A D / arrows / stick  run     Space / south button  jump     S  drop through a ledge
//   Tab  the bindings: up and down choose, Enter, then press what you want; Backspace: the defaults
//
// Everything is made in code: no files.
#include "ek.h"

#define MAP_W 60u
#define MAP_H 24u
#define TILE 16u

enum { LEFT, RIGHT, UP, DOWN, JUMP, ACTIONS };
static const char *const action_names[ACTIONS] = { "left", "right", "up", "drop", "jump" };

enum { IDLE, RUN, AIR, CLIPS };
static const ek_sprite_clip_t clips[CLIPS] = {
  [IDLE] = { .first = 0, .count = 2, .fps = 2 },
  [RUN]  = { .first = 2, .count = 4, .fps = 12 },
  [AIR]  = { .first = 3, .count = 1 },
};
static const ek_sheet_t player_sheet = { .cell_width = 16, .cell_height = 16, .columns = 6 };
static const ek_sheet_t tile_sheet = { .cell_width = TILE, .cell_height = TILE, .columns = 48 };

static const ek_emitter_t dust = { .life = { 0.2f, 0.45f }, .speed = { 8, 26 }, .direction = { 0, -1, 0 }, .spread = 150, .flat = true,
                                   .size = { 2, 4 }, .color = { 190, 170, 140, 160 }, .drag = 3 };
static const ek_emitter_t sparks = { .rate = 14, .life = { 0.6f, 1.4f }, .speed = { 6, 22 }, .flat = true, .size = { 1, 2.5f }, .size_end = 0.3f,
                                     .color = { 140, 230, 255, 255 }, .box = { 10, 12, 0 }, .fade_in = 0.1f };
static const ek_emitter_t flame = { .rate = 70, .life = { 0.35f, 0.8f }, .speed = { 14, 34 }, .direction = { 0, -1, 0 }, .spread = 35, .flat = true,
                                    .size = { 4, 7 }, .color = { 255, 190, 70, 200 }, .color_end = { 220, 30, 10, 0 }, .box = { 5, 0, 0 } };

typedef struct {
  ek_actions_t actions;
  ek_request_t load;
  bool binding_open, listening;
  u32 chosen;
  ek_tilemap_t map;
  ek_texture_t tiles, player;
  ek_vec2_t pos, vel; // the box's top left
  bool grounded, facing_left;
  f32 coyote;         // seconds since the ground
  ek_sprite_player_t anim;
  ek_particles_t dust, sparks, flame;
  ek_trail_t trail;
  ek_sound_t step, hum;
  ek_vec2_t crystal, torch, camera;
} demo_t;

static void bind_defaults(ek_actions_t *a) {
  for (u32 i = 0; i < ACTIONS; i++) ek_action_clear(a, i);
  ek_action_bind(a, LEFT, ek_bind_key(EK_KEY_A));
  ek_action_bind(a, LEFT, ek_bind_key(EK_KEY_LEFT));
  ek_action_bind(a, LEFT, ek_bind_axis(EK_PAD_AXIS_LEFT_X, -1));
  ek_action_bind(a, RIGHT, ek_bind_key(EK_KEY_D));
  ek_action_bind(a, RIGHT, ek_bind_key(EK_KEY_RIGHT));
  ek_action_bind(a, RIGHT, ek_bind_axis(EK_PAD_AXIS_LEFT_X, 1));
  ek_action_bind(a, UP, ek_bind_key(EK_KEY_W));
  ek_action_bind(a, UP, ek_bind_key(EK_KEY_UP));
  ek_action_bind(a, DOWN, ek_bind_key(EK_KEY_S));
  ek_action_bind(a, DOWN, ek_bind_key(EK_KEY_DOWN));
  ek_action_bind(a, DOWN, ek_bind_axis(EK_PAD_AXIS_LEFT_Y, 1));
  ek_action_bind(a, JUMP, ek_bind_key(EK_KEY_SPACE));
  ek_action_bind(a, JUMP, ek_bind_pad(EK_PAD_SOUTH));
}

static void put(u8 *rgba, u32 stride, u32 x, u32 y, ek_color_t c) { EK_MEM_COPY(rgba + ((u64)y * stride + x) * 4u, &c, 4); }

// The 47 rock pieces, a lit rim on every side (and inner corner) that opens on the cave, then a wooden ledge.
static ek_texture_t make_tiles(ek_t *e) {
  ek_temp_t t = ek_scratch_begin(NULL);
  u32 w = 48u * TILE;
  u8 *px = EK_PUSH_ARRAY(t.arena, u8, (u64)w * TILE * 4u);
  for (u32 piece = 0; piece < 47u; piece++) {
    u32 mask = ek_autotile_blob_mask(piece);
    for (u32 y = 0; y < TILE; y++) {
      for (u32 x = 0; x < TILE; x++) {
        u32 r = TILE - 1u - x, b = TILE - 1u - y, edge = 99;
        if (!(mask & 1u)) edge = EK_MIN(edge, y);
        if (!(mask & 4u)) edge = EK_MIN(edge, r);
        if (!(mask & 16u)) edge = EK_MIN(edge, b);
        if (!(mask & 64u)) edge = EK_MIN(edge, x);
        if (!(mask & 2u)) edge = EK_MIN(edge, EK_MAX(y, r));
        if (!(mask & 8u)) edge = EK_MIN(edge, EK_MAX(b, r));
        if (!(mask & 32u)) edge = EK_MIN(edge, EK_MAX(b, x));
        if (!(mask & 128u)) edge = EK_MIN(edge, EK_MAX(y, x));
        u32 grain = ek_hash_rand(3, (u64)y * TILE + x) % 9u;
        ek_color_t c = EK_COLOR((u8)(38u + grain), (u8)(34u + grain), (u8)(52u + grain), 255);
        if (edge < 4u) c = EK_COLOR((u8)(74u + grain), (u8)(62u + grain), (u8)(84u + grain), 255);
        if (edge < 2u) c = !(mask & 1u) && y < 2u ? EK_COLOR(96, 186, 120, 255) : EK_COLOR(112, 96, 118, 255);
        put(px, w, piece * TILE + x, y, c);
      }
    }
  }
  for (u32 y = 0; y < 4u; y++) {
    for (u32 x = 0; x < TILE; x++) put(px, w, 47u * TILE + x, y, y ? EK_COLOR(122, 84, 52, 255) : EK_COLOR(176, 128, 80, 255));
  }
  ek_texture_t tex = ek_texture_create_pro(e, w, TILE, px, &(ek_texture_config_t){ .filter = EK_FILTER_NEAREST });
  ek_temp_end(t);
  return tex;
}

// Six cells: two standing (a blink), four running (the legs scissor).
static ek_texture_t make_player(ek_t *e) {
  static const s32 legs[6][2] = { { -2, 2 }, { -2, 2 }, { -4, 4 }, { -1, 1 }, { 4, -4 }, { 1, -1 } };
  ek_temp_t t = ek_scratch_begin(NULL);
  u32 w = 6u * 16u;
  u8 *px = EK_PUSH_ARRAY(t.arena, u8, (u64)w * 16u * 4u);
  for (u32 f = 0; f < 6u; f++) {
    u32 bob = f == 3u || f == 5u ? 1u : 0u;
    for (u32 y = 2; y < 12u; y++) {
      for (u32 x = 4; x < 12u; x++) {
        bool corner = (y == 2 || y == 11) && (x == 4 || x == 11);
        if (!corner) put(px, w, f * 16u + x, y - bob + 1u, y < 7u ? EK_COLOR(244, 214, 170, 255) : EK_COLOR(214, 84, 74, 255));
      }
    }
    if (f != 1u) {
      put(px, w, f * 16u + 9u, 6u - bob, EK_COLOR(30, 24, 40, 255));
      put(px, w, f * 16u + 11u, 6u - bob, EK_COLOR(30, 24, 40, 255));
    }
    for (u32 leg = 0; leg < 2u; leg++) {
      for (u32 y = 0; y < 3u; y++) {
        u32 x = (u32)(7 + legs[f][leg] * (s32)(y + 1u) / 3);
        put(px, w, f * 16u + x, 13u + y, EK_COLOR(60, 50, 90, 255));
        put(px, w, f * 16u + x + 1u, 13u + y, EK_COLOR(60, 50, 90, 255));
      }
    }
  }
  ek_texture_t tex = ek_texture_create_pro(e, w, 16, px, &(ek_texture_config_t){ .filter = EK_FILTER_NEAREST });
  ek_temp_end(t);
  return tex;
}

static ek_sound_t make_sound(ek_t *e, u32 count, bool hum) {
  ek_temp_t t = ek_scratch_begin(NULL);
  f32 *s = EK_PUSH_ARRAY(t.arena, f32, count);
  for (u32 i = 0; i < count; i++) {
    f32 at = (f32)i / 48000.0f, left = 1.0f - (f32)i / (f32)count;
    s[i] = hum ? 0.16f * ek_sinf(2.0f * EK_PI * 220.0f * at) + 0.1f * ek_sinf(2.0f * EK_PI * 331.0f * at) * (1.0f + ek_sinf(2.0f * EK_PI * 2.0f * at))
               : 0.25f * (ek_hash_rand_f32(9, i / 6u) - 0.5f) * left * left;
  }
  ek_sound_t sound = ek_sound_create(e, s, count, 1, 48000);
  ek_temp_end(t);
  return sound;
}

static void make_map(ek_arena_t *arena, ek_tilemap_t *map) {
  u8 *kinds = EK_PUSH_ARRAY(arena, u8, 48);
  EK_MEM_SET(kinds, EK_TILE_SOLID, 47);
  kinds[47] = EK_TILE_ONE_WAY;
  ek_temp_t t = ek_scratch_begin(arena);
  u8 *rock = EK_PUSH_ARRAY(t.arena, u8, MAP_W * MAP_H);
  ek_noise_pattern_t hills = { .kind = EK_NOISE_GRADIENT, .seed = 11, .octaves = 2 };
  for (u32 x = 0; x < MAP_W; x++) {
    s32 ground = 18 + (s32)ek_floorf(3.0f * ek_noise_2d(&hills, (f32)x / 7.0f, 0.5f) + 0.5f);
    s32 roof = 3 + (s32)ek_floorf(2.5f * ek_noise_2d(&hills, (f32)x / 6.0f, 9.5f) + 0.5f);
    for (u32 y = 0; y < MAP_H; y++) rock[y * MAP_W + x] = (s32)y >= ground || (s32)y <= roof || x < 2u || x >= MAP_W - 2u;
  }
  *map = ek_tilemap_make(arena, MAP_W, MAP_H, (f32)TILE);
  map->kinds = kinds;
  map->kind_count = 48;
  for (u32 y = 0; y < MAP_H; y++) {
    for (u32 x = 0; x < MAP_W; x++) {
      if (rock[y * MAP_W + x]) ek_tilemap_set(map, (s32)x, (s32)y, ek_tile(ek_autotile_blob(rock, MAP_W, MAP_H, (s32)x, (s32)y, true)));
      else if ((x / 5u) % 2u && (y == 13u - (x / 10u) % 2u * 3u)) ek_tilemap_set(map, (s32)x, (s32)y, ek_tile(47));
    }
  }
  ek_temp_end(t);
}

// A point standing on the ground under tile column x.
static ek_vec2_t on_ground(const ek_tilemap_t *map, u32 x) {
  ek_tile_hit_t h = ek_tilemap_raycast(map, (ek_vec2_t){ ((f32)x + 0.5f) * (f32)TILE, 9.5f * (f32)TILE }, (ek_vec2_t){ 0, 1000 });
  return h.point;
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "35: the game kit", .width = 1280, .height = 720, .canvas_width = 426, .canvas_height = 240 })) return NULL;
  ek_arena_t *arena = ek_arena(e);
  demo_t *s = EK_PUSH(arena, demo_t);
  bind_defaults(&s->actions);
  s->load = ek_save_read(e, "bindings.txt");
  make_map(arena, &s->map);
  s->tiles = make_tiles(e);
  s->player = make_player(e);
  s->step = make_sound(e, 2400, false);
  s->hum = make_sound(e, 48000, true);
  s->dust = ek_particles_make(arena, 256, 1);
  s->sparks = ek_particles_make(arena, 128, 2);
  s->flame = ek_particles_make(arena, 256, 3);
  ek_vec2_t start = on_ground(&s->map, 8);
  s->pos = (ek_vec2_t){ start.x - 4.0f, start.y - 14.0f };
  s->crystal = on_ground(&s->map, 24);
  s->torch = on_ground(&s->map, 13);
  s->camera = start;
  // Distances in pixels: full volume within 30, silent past 320.
  ek_sound_play_pro(e, s->hum, &(ek_play_t){ .loop = true, .spatial = &(ek_spatial_t){ .position = { s->crystal.x, s->crystal.y, 0 },
                    .full_distance = 30, .range = 320, .falloff = EK_FALLOFF_LINEAR } });
  return s;
}

static void bindings_update(ek_t *e, demo_t *s) {
  if (s->listening) {
    ek_bind_t bind;
    if (ek_key_pressed(e, EK_KEY_ESCAPE)) {
      s->listening = false;
    } else if (ek_bind_capture(ek_input(e), &bind)) {
      u32 before = ek_action_find(&s->actions, bind);
      if (before < ACTIONS) ek_action_unbind(&s->actions, before, bind); // one thing does one thing
      ek_action_clear(&s->actions, s->chosen);
      ek_action_bind(&s->actions, s->chosen, bind);
      s->listening = false;
      ek_temp_t t = ek_scratch_begin(NULL);
      sp_str_t text = ek_actions_write(t.arena, &s->actions, action_names, ACTIONS);
      ek_request_free(e, ek_save_write(e, "bindings.txt", text.data, text.len));
      ek_temp_end(t);
    }
    return;
  }
  if (ek_key_repeated(e, EK_KEY_DOWN)) s->chosen = (s->chosen + 1u) % ACTIONS;
  if (ek_key_repeated(e, EK_KEY_UP)) s->chosen = (s->chosen + ACTIONS - 1u) % ACTIONS;
  if (ek_key_pressed(e, EK_KEY_ENTER)) s->listening = true;
  if (ek_key_pressed(e, EK_KEY_BACKSPACE)) {
    bind_defaults(&s->actions);
    ek_request_free(e, ek_save_delete(e, "bindings.txt"));
  }
}

static void player_update(ek_t *e, demo_t *s, f32 dt) {
  ek_actions_t *a = &s->actions;
  f32 move = ek_action_vec2(a, LEFT, RIGHT, EK_ACTIONS_MAX, EK_ACTIONS_MAX).x;
  bool drop = ek_action_down(a, DOWN);
  s->vel.x += (move * 110.0f - s->vel.x) * EK_MIN(dt * 14.0f, 1.0f);
  s->vel.y = EK_MIN(s->vel.y + 620.0f * dt, 320.0f);
  s->coyote = s->grounded ? 0.0f : s->coyote + dt;
  if (ek_action_pressed(a, JUMP) && s->coyote < 0.1f) {
    s->vel.y = -235.0f;
    s->coyote = 1.0f;
    ek_particles_emit(&s->dust, &dust, (ek_vec3_t){ s->pos.x + 4.0f, s->pos.y + 14.0f, 0 }, 8);
  }
  if (ek_action_released(a, JUMP) && s->vel.y < 0.0f) s->vel.y *= 0.45f; // a short press, a short jump
  f32 fall = s->vel.y;
  ek_tile_move_t m = ek_tilemap_move(&s->map, (ek_rect_t){ s->pos.x, s->pos.y, 8, 14 }, (ek_vec2_t){ s->vel.x * dt, s->vel.y * dt }, drop);
  s->pos = (ek_vec2_t){ m.box.x, m.box.y };
  if (m.left || m.right) s->vel.x = 0.0f;
  if (m.floor || m.ceiling) s->vel.y = 0.0f;
  ek_vec3_t feet = { s->pos.x + 4.0f, s->pos.y + 14.0f, 0 };
  if (m.floor && !s->grounded && fall > 120.0f) ek_particles_emit(&s->dust, &dust, feet, 12);
  s->grounded = m.floor;

  if (move != 0.0f) s->facing_left = move < 0.0f;
  ek_sprite_player_play(&s->anim, !s->grounded ? AIR : ek_absf(s->vel.x) > 12.0f ? RUN : IDLE, false);
  ek_sprite_player_update(&s->anim, clips, CLIPS, dt);
  if (s->anim.clip == RUN && (ek_sprite_player_entered(&s->anim, 0) || ek_sprite_player_entered(&s->anim, 2))) { // a foot lands
    ek_sound_play_pro(e, s->step, &(ek_play_t){ .pitch = 0.9f + 0.2f * ek_rng_f32(ek_rng(e)) });
    ek_particles_emit(&s->dust, &dust, feet, 2);
  }
}

static void label_draw(ek_t *e, sp_str_t text, ek_vec2_t at, ek_color_t color) {
  ek_draw_text_pro(e, text, at, &(ek_text_style_t){ .font = ek_font_builtin(e, EK_FONT_PIXEL), .size = 8, .color = color });
}

static void draw_bindings(ek_t *e, demo_t *s) {
  ek_draw_rect(e, (ek_rect_t){ 93, 50, 240, 132 }, EK_COLOR(12, 10, 20, 225));
  label_draw(e, sp_cstr_as_str("BINDINGS"), (ek_vec2_t){ 103, 58 }, EK_WHITE);
  for (u32 i = 0; i < ACTIONS; i++) {
    f32 y = 76.0f + (f32)i * 14.0f;
    if (i == s->chosen) ek_draw_rect(e, (ek_rect_t){ 98, y - 3.0f, 230, 13 }, EK_COLOR(90, 70, 130, 255));
    label_draw(e, sp_cstr_as_str(action_names[i]), (ek_vec2_t){ 103, y }, EK_WHITE);
    f32 x = 150.0f;
    ek_temp_t t = ek_scratch_begin(NULL);
    for (u32 k = 0; k < EK_ACTION_BINDS && !(s->listening && i == s->chosen); k++) {
      sp_str_t label = ek_bind_label(e, t.arena, s->actions.actions[i].binds[k]);
      if (!label.len) continue;
      label_draw(e, label, (ek_vec2_t){ x, y }, EK_COLOR(180, 220, 255, 255));
      x += (f32)(label.len + 2u) * 6.0f;
    }
    ek_temp_end(t);
    if (s->listening && i == s->chosen) label_draw(e, sp_cstr_as_str("press something..."), (ek_vec2_t){ x, y }, EK_YELLOW);
  }
  label_draw(e, sp_cstr_as_str("Up Down  Enter: change"), (ek_vec2_t){ 103, 154 }, EK_GRAY);
  label_draw(e, sp_cstr_as_str("Backspace: defaults  Tab: close"), (ek_vec2_t){ 103, 166 }, EK_GRAY);
}

void ek_game_frame(ek_t *e, void *state) {
  demo_t *s = state;
  f32 dt = EK_MIN(ek_frame_dt(e), 1.0f / 30.0f);
  ek_request_status_t loaded = ek_request_status(e, s->load);
  if (loaded == EK_REQUEST_DONE) {
    ek_temp_t t = ek_scratch_begin(NULL);
    sp_mem_slice_t bytes;
    if (ek_request_take(e, s->load, t.arena, &bytes) == EK_OK) {
      ek_actions_read(&s->actions, (sp_str_t){ .data = (const c8 *)bytes.data, .len = (u32)bytes.len }, action_names, ACTIONS);
    }
    ek_temp_end(t);
  } else if (loaded == EK_REQUEST_FAILED) { // no save yet: the defaults stay
    ek_request_free(e, s->load);
  }
  ek_actions_update(e, &s->actions);
  if (ek_key_pressed(e, EK_KEY_TAB) && !s->listening) s->binding_open = !s->binding_open;
  else if (s->binding_open) bindings_update(e, s);
  if (!s->binding_open) player_update(e, s, dt);

  ek_vec2_t mid = { s->pos.x + 4.0f, s->pos.y + 7.0f };
  ek_particles_stream(&s->sparks, &sparks, (ek_vec3_t){ s->crystal.x, s->crystal.y - 10.0f, 0 }, dt);
  ek_particles_stream(&s->flame, &flame, (ek_vec3_t){ s->torch.x, s->torch.y - 12.0f, 0 }, dt);
  ek_particles_update(&s->sparks, &sparks, dt);
  ek_particles_update(&s->flame, &flame, dt);
  ek_particles_update(&s->dust, &dust, dt);
  ek_trail_update(&s->trail, (ek_vec3_t){ mid.x, mid.y, 0 }, 2.0f, 0.3f, dt);
  ek_listener_set(e, &(ek_listener_t){ .position = { mid.x, mid.y, 0 } });

  ek_vec2_t screen = { (f32)ek_canvas_width(e), (f32)ek_canvas_height(e) };
  f32 follow = EK_MIN(dt * 6.0f, 1.0f);
  s->camera.x += (mid.x - s->camera.x) * follow;
  s->camera.y += (mid.y - s->camera.y) * follow;
  ek_camera2d_t cam = { .offset = { screen.x * 0.5f, screen.y * 0.5f }, .zoom = 1.0f, .target = {
    ek_floorf(EK_CLAMP(s->camera.x, screen.x * 0.5f, (f32)(MAP_W * TILE) - screen.x * 0.5f)),
    ek_floorf(EK_CLAMP(s->camera.y, screen.y * 0.5f, (f32)(MAP_H * TILE) - screen.y * 0.5f)) } };

  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(20, 17, 30, 255));
  EK_CAMERA(e, &cam) {
    ek_draw_tilemap(e, s->tiles, &tile_sheet, &s->map, ek_camera2d_bounds(&cam, screen), EK_WHITE);
    ek_draw_rect(e, (ek_rect_t){ s->torch.x - 1.5f, s->torch.y - 12.0f, 3, 12 }, EK_COLOR(122, 84, 52, 255));
    ek_draw_triangle(e, (ek_vec2_t){ s->crystal.x, s->crystal.y - 20.0f }, (ek_vec2_t){ s->crystal.x + 6.0f, s->crystal.y },
                     (ek_vec2_t){ s->crystal.x - 6.0f, s->crystal.y }, EK_COLOR(90, 190, 240, 255));
    EK_BLEND(e, EK_BLEND_ADD) {
      ek_draw_particles(e, &s->sparks, &sparks, (ek_texture_t){0}, NULL);
      ek_draw_particles(e, &s->flame, &flame, (ek_texture_t){0}, NULL);
      ek_draw_trail(e, &s->trail, 0.3f, 9.0f, EK_COLOR(214, 84, 74, 120), EK_COLOR(90, 40, 140, 0));
    }
    ek_draw_particles(e, &s->dust, &dust, (ek_texture_t){0}, NULL);
    u32 cell = clips[s->anim.clip].first + s->anim.frame;
    ek_draw_sprite(e, s->player, &player_sheet, cell, (ek_vec2_t){ ek_floorf(mid.x + 0.5f), ek_floorf(s->pos.y + 6.5f) },
                   (ek_vec2_t){ s->facing_left ? -1.0f : 1.0f, 1.0f }, 0.0f, EK_WHITE);
  }
  if (s->binding_open) draw_bindings(e, s);
  else label_draw(e, sp_cstr_as_str("Tab: bindings"), (ek_vec2_t){ 6, 6 }, EK_COLOR(255, 255, 255, 120));
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
