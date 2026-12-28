// Sample 32: fields of grass. Rolling hills covered in blades made on the GPU
// from nothing but their index (grass.bento, after Ghost of Tsushima's
// procedural grass): each one jittered in its tile, gathered in clumps that
// share height, facing and colour, curved along a Bézier spine, bent by gusts
// of wind that travel across the field, rounded and lit like the meshes are
// (ek_scene_shared: the sun's cascaded shadows, the sky's light, light through
// the blades when the sun is behind them, haze in the distance). The ground
// (terrain.bento) reads the same heights from a game buffer and takes the
// colour of the blades' tops where they thin out.
//
// The CPU only picks tiles: every 8 m tile the camera sees, at a level of
// detail by distance (15 vertices a blade near, 9 and 5 further, fewer blades
// and wider); one draw per level. Blade i is the same blade at every level.
//
//   right drag  look        WASD  move     Q E  down, up    shift  faster
//   T  the camera's slow tour on / off     H  the panel     Esc  quit
//
// Draws through ek.h only.
#include "ek.h"

#define GRASS_N 257u             // terrain vertices a side
#define GRASS_CELL 2.0f          // metres between them
#define GRASS_SIZE ((f32)(GRASS_N - 1u) * GRASS_CELL)
#define GRASS_TILE 4.0f          // metres a side of a grass tile (4 m tiles tighten frustum culling, LODs and front-to-back early-Z)
#define GRASS_TILES 128u         // tiles a side (GRASS_SIZE / GRASS_TILE)
#define GRASS_LEVELS 6u
#define GRASS_MAX_TILES (GRASS_TILES * GRASS_TILES)
#define GRASS_MAX_DRAW_TILES 4096u // per-draw cap (fits well inside EK_RENDER_PROGRAM3D_PARAMS's 64 KB)
#define GRASS_SEED 0x5EEDu

// Must match grass_shared.bento's params (f32x4s after the draw's header).
typedef struct {
  f32 time, wind, wind_x, wind_z;          // 0
  f32 tile_size; u32 blades, segments, max_blades; // 1: blades a tile at this level, segments, the nearest level's
  f32 origin_x, origin_z, cell; u32 n;     // 2
  f32 height, width, dense, reach;         // 3: dense: full density out to there
  f32 clump, lean, pad4; u32 seed;         // 4
  f32 root[4];                             // 5: linear
  f32 tip[4];                              // 6: linear; w: translucency
  f32 dry[4];                              // 7: linear; w: roughness
  u32 tiles[GRASS_MAX_DRAW_TILES];         // 8: x | z << 16
} grass_params_t;

_Static_assert(sizeof(grass_params_t) == 8u * 16u + GRASS_MAX_DRAW_TILES * 4u, "grass params: f32x4s, then the tiles");

typedef struct {
  ek_shader3d_t grass, terrain;
  ek_buffer_t heights;          // GRASS_N x GRASS_N f32
  ek_buffer_t ground_indices;   // the grid's triangles
  ek_buffer_t blade_indices[GRASS_LEVELS];
  u32 blade_index_count[GRASS_LEVELS];
  f32 *height;                  // the same heights on the CPU (the camera stays above them)
  f32 tile_lo[GRASS_MAX_TILES], tile_hi[GRASS_MAX_TILES]; // each tile's lowest and highest ground
  ek_environment_t sky;
  ek_camera3d_t camera;
  grass_params_t params;
  f32 time;
  // Settings (the panel's).
  f32 sun_height, sun_turn;     // degrees
  f32 baked_height, baked_turn; // the sky's
  f32 wind, wind_turn, blade_height, blade_width, density, dense, reach, fog, exposure, bloom;
  bool grass_shadows, tour, panel;
  f32 tour_t;
  u32 blades_drawn, tiles_drawn[GRASS_LEVELS];
} demo_t;

// Six LOD tiers matched tightly to the dense^2 / d^2 falloff so few culled (keep == 0) blades reach the vertex shader.
// Level 0 is the closest full-density ring (5 segments, casts shadows); level 1 finishes the full-density ring at 4 segments.
static const u32 grass_segments[GRASS_LEVELS] = { 5u, 4u, 3u, 2u, 2u, 1u };
static const f32 grass_cap[GRASS_LEVELS] = { 1.0f, 1.0f, 0.55f, 0.24f, 0.095f, 0.035f };

// ---------------------------------------------------------------------------
// Terrain

static f32 demo_height_at(f32 x, f32 z) {
  ek_noise_pattern_t hills = { .kind = EK_NOISE_GRADIENT, .seed = GRASS_SEED, .octaves = 4 };
  ek_noise_pattern_t swell = { .kind = EK_NOISE_GRADIENT, .seed = GRASS_SEED + 1u, .octaves = 2 };
  f32 h = 16.0f * ek_noise_2d(&hills, x / 170.0f, z / 170.0f) + 2.5f * ek_noise_2d(&swell, x / 35.0f, z / 35.0f);
  // A gentler meadow round the start, hills rising towards the edges.
  f32 r = ek_sqrtf(x * x + z * z);
  f32 calm = ek_clampf((r - 40.0f) / 160.0f, 0.0f, 1.0f);
  return h * (0.35f + 0.65f * calm) + calm * calm * 18.0f;
}

// The ground's height, on the same triangles as the mesh and grass_shared::ground.
static f32 demo_ground(const demo_t *s, f32 x, f32 z) {
  f32 gx = ek_clampf((x + GRASS_SIZE * 0.5f) / GRASS_CELL, 0.0f, (f32)(GRASS_N - 1u) - 0.001f);
  f32 gz = ek_clampf((z + GRASS_SIZE * 0.5f) / GRASS_CELL, 0.0f, (f32)(GRASS_N - 1u) - 0.001f);
  u32 ix = (u32)gx, iz = (u32)gz;
  f32 fx = gx - (f32)ix, fz = gz - (f32)iz;
  const f32 *h = s->height + (u64)iz * GRASS_N + ix;
  if (fx >= fz) return h[0] + fx * (h[1] - h[0]) + fz * (h[GRASS_N + 1u] - h[1]);
  return h[0] + fx * (h[GRASS_N + 1u] - h[GRASS_N]) + fz * (h[GRASS_N] - h[0]);
}

static void demo_terrain(ek_t *e, demo_t *s) {
  u64 n = (u64)GRASS_N * GRASS_N;
  s->height = EK_PUSH_ARRAY(ek_arena(e), f32, n);
  for (u32 z = 0; z < GRASS_N; z++) {
    for (u32 x = 0; x < GRASS_N; x++) {
      s->height[(u64)z * GRASS_N + x] = demo_height_at((f32)x * GRASS_CELL - GRASS_SIZE * 0.5f, (f32)z * GRASS_CELL - GRASS_SIZE * 0.5f);
    }
  }
  s->heights = ek_buffer_create(e, s->height, n * sizeof(f32));
  // Each cell cut from (0, 0) to (1, 1), counter-clockwise from above.
  u32 cells = GRASS_N - 1u;
  ek_temp_t t = ek_scratch_begin(NULL);
  u32 *idx = EK_PUSH_ARRAY(t.arena, u32, (u64)cells * cells * 6u);
  u32 k = 0;
  for (u32 z = 0; z < cells; z++) {
    for (u32 x = 0; x < cells; x++) {
      u32 a = z * GRASS_N + x, b = a + 1u, c = a + GRASS_N + 1u, d = a + GRASS_N;
      idx[k++] = a, idx[k++] = d, idx[k++] = c;
      idx[k++] = a, idx[k++] = c, idx[k++] = b;
    }
  }
  s->ground_indices = ek_buffer_create(e, idx, (u64)k * 4u);
  // The blades' ribbons: pairs up the blade, then the tip.
  for (u32 l = 0; l < GRASS_LEVELS; l++) {
    u32 seg = grass_segments[l], m = 0;
    u32 bi[64];
    for (u32 q = 0; q + 1u < seg; q++) {
      u32 v = 2u * q;
      bi[m++] = v, bi[m++] = v + 1u, bi[m++] = v + 3u;
      bi[m++] = v, bi[m++] = v + 3u, bi[m++] = v + 2u;
    }
    bi[m++] = 2u * (seg - 1u), bi[m++] = 2u * (seg - 1u) + 1u, bi[m++] = 2u * seg;
    s->blade_indices[l] = ek_buffer_create(e, bi, (u64)m * 4u);
    s->blade_index_count[l] = m;
  }
  ek_temp_end(t);
  // Each tile's ground, low and high, for culling.
  u32 per = (u32)(GRASS_TILE / GRASS_CELL);
  for (u32 tz = 0; tz < GRASS_TILES; tz++) {
    for (u32 tx = 0; tx < GRASS_TILES; tx++) {
      f32 lo = 1e9f, hi = -1e9f;
      for (u32 z = tz * per; z <= (tz + 1u) * per && z < GRASS_N; z++) {
        for (u32 x = tx * per; x <= (tx + 1u) * per && x < GRASS_N; x++) {
          f32 h = s->height[(u64)z * GRASS_N + x];
          lo = EK_MIN(lo, h);
          hi = EK_MAX(hi, h);
        }
      }
      s->tile_lo[tz * GRASS_TILES + tx] = lo;
      s->tile_hi[tz * GRASS_TILES + tx] = hi;
    }
  }
}

// ---------------------------------------------------------------------------
// Sky and sun

static ek_vec3_t demo_sun_dir(const demo_t *s) {
  f32 h = ek_radians(s->sun_height), t = ek_radians(s->sun_turn);
  // Where sunlight goes: from the sun, down into the field.
  return ek_vec3_negate((ek_vec3_t){ ek_sinf(t) * ek_cosf(h), ek_sinf(h), -ek_cosf(t) * ek_cosf(h) });
}

static void demo_bake_sky(ek_t *e, demo_t *s) {
  if (s->sky.v) ek_environment_unload(e, s->sky);
  f32 low = ek_clampf(1.0f - s->sun_height / 40.0f, 0.0f, 1.0f); // golden near the horizon
  s->sky = ek_environment_sky(e, &(ek_sky_t){
    .sun_direction = demo_sun_dir(s),
    .sun_color = ek_color_mix(EK_COLOR(255, 246, 228, 255), EK_COLOR(255, 170, 90, 255), low),
    .sun_intensity = 1.0f,
    .zenith = ek_color_mix(EK_COLOR(70, 120, 200, 255), EK_COLOR(60, 90, 160, 255), low),
    .horizon = ek_color_mix(EK_COLOR(200, 215, 230, 255), EK_COLOR(250, 190, 130, 255), low),
    .ground = EK_COLOR(60, 64, 40, 255),
    .size = 512,
  });
  s->baked_height = s->sun_height;
  s->baked_turn = s->sun_turn;
}

// ---------------------------------------------------------------------------
// Grass tiles

static void demo_grass(ek_t *e, demo_t *s, f32 aspect) {
  ek_mat4_t vp = ek_mat4_mul(ek_camera3d_projection(&s->camera, aspect), ek_camera3d_view(&s->camera));
  ek_frustum_t fr = ek_frustum_from_mat4(vp);
  ek_vec3_t cam = s->camera.position;
  u32 max_blades = (u32)(s->density * GRASS_TILE * GRASS_TILE);
  max_blades = EK_MAX(max_blades / 16u * 16u, 16u);
  grass_params_t *p = &s->params;
  f32 blade_top = s->blade_height * 2.2f;
  ek_vec2_t wind = { ek_cosf(ek_radians(s->wind_turn)), ek_sinf(ek_radians(s->wind_turn)) };
  s->blades_drawn = 0;
  // The tiles in view, keyed by level then distance: each level's draw goes near to far, so the depth test throws
  // away most of what's hidden behind the first blades before it is shaded.
  ek_temp_t t = ek_scratch_begin(NULL);
  u64 *keys = EK_PUSH_ARRAY(t.arena, u64, GRASS_MAX_TILES);
  u64 *tmp = EK_PUSH_ARRAY(t.arena, u64, GRASS_MAX_TILES);
  u32 visible = 0;
  f32 half_size = GRASS_SIZE * 0.5f;
  s32 tx0 = EK_MAX((s32)ek_floorf((cam.x - s->reach + half_size) / GRASS_TILE), 0);
  s32 tx1 = EK_MIN((s32)ek_floorf((cam.x + s->reach + half_size) / GRASS_TILE), (s32)GRASS_TILES - 1);
  s32 tz0 = EK_MAX((s32)ek_floorf((cam.z - s->reach + half_size) / GRASS_TILE), 0);
  s32 tz1 = EK_MIN((s32)ek_floorf((cam.z + s->reach + half_size) / GRASS_TILE), (s32)GRASS_TILES - 1);
  f32 near_ring = EK_MIN(s->dense * 0.72f, 11.0f);
  for (s32 tz = tz0; tz <= tz1; tz++) {
    for (s32 tx = tx0; tx <= tx1; tx++) {
      u32 i = (u32)tz * GRASS_TILES + (u32)tx;
      ek_aabb_t b = {
        { (f32)tx * GRASS_TILE - half_size, s->tile_lo[i] - 0.2f, (f32)tz * GRASS_TILE - half_size },
        { (f32)(tx + 1) * GRASS_TILE - half_size, s->tile_hi[i] + blade_top, (f32)(tz + 1) * GRASS_TILE - half_size },
      };
      // The tile's nearest point: its density (grass_shared's: everything out to dense, then dense² / d²).
      ek_vec3_t c = { ek_clampf(cam.x, b.min.x, b.max.x), ek_clampf(cam.y, b.min.y, b.max.y), ek_clampf(cam.z, b.min.z, b.max.z) };
      f32 d = ek_vec3_length(ek_vec3_sub(c, cam));
      if (d > s->reach || !ek_frustum_aabb(&fr, b)) continue;
      f32 density = d <= s->dense ? 1.0f : (s->dense * s->dense) / (d * d);
      u64 level = GRASS_LEVELS - 1u;
      if (d <= near_ring) {
        level = 0u;
      } else {
        for (u32 l = 1u; l + 1u < GRASS_LEVELS; l++) {
          if (density > grass_cap[l + 1u]) { level = l; break; }
        }
      }
      // Level, then distance in centimetres, then the tile.
      keys[visible++] = level << 56 | (u64)(d * 100.0f) << 24 | i;
    }
  }
  ek_sort_u64(keys, NULL, tmp, NULL, visible, 0, 64);
  u32 next = 0;
  // One draw a level: its tiles go into the params.
  for (u32 l = 0; l < GRASS_LEVELS; l++) {
    u32 count = 0;
    ek_aabb_t box = { { 1e9f, 1e9f, 1e9f }, { -1e9f, -1e9f, -1e9f } };
    for (; next < visible && (keys[next] >> 56) == l; next++) {
      if (count == GRASS_MAX_DRAW_TILES) continue;
      u32 i = (u32)(keys[next] & 0xFFFFFFu), tx = i % GRASS_TILES, tz = i / GRASS_TILES;
      p->tiles[count++] = tx | tz << 16;
      box.min = ek_vec3_min(box.min, (ek_vec3_t){ (f32)tx * GRASS_TILE - half_size, s->tile_lo[i] - 0.2f, (f32)tz * GRASS_TILE - half_size });
      box.max = ek_vec3_max(box.max, (ek_vec3_t){ (f32)(tx + 1u) * GRASS_TILE - half_size, s->tile_hi[i] + blade_top, (f32)(tz + 1u) * GRASS_TILE - half_size });
    }
    s->tiles_drawn[l] = count;
    if (!count || !s->grass.v) continue;
    u32 blades = (u32)ek_ceilf(grass_cap[l] * (f32)max_blades);
    blades = EK_CLAMP(blades, 1u, max_blades);
    p->time = s->time;
    p->wind = s->wind;
    p->wind_x = wind.x;
    p->wind_z = wind.y;
    p->tile_size = GRASS_TILE;
    p->blades = blades;
    p->segments = grass_segments[l];
    p->max_blades = max_blades;
    p->origin_x = -GRASS_SIZE * 0.5f;
    p->origin_z = -GRASS_SIZE * 0.5f;
    p->cell = GRASS_CELL;
    p->n = GRASS_N;
    p->height = s->blade_height;
    p->width = s->blade_width;
    p->dense = s->dense;
    p->reach = s->reach;
    p->clump = 1.6f;
    p->lean = 0.3f;
    p->seed = GRASS_SEED;
    ek_draw_shader3d(e, s->grass, &(ek_shader3d_draw_t){
      .vertices = s->blade_index_count[l],
      .instances = count * blades,
      .indices = s->blade_indices[l],
      .params = p,
      .params_size = (u32)(8u * 16u + ((count + 3u) & ~3u) * 4u),
      .buffers = { s->heights },
      .bounds = box,
      // Only the two nearest rings cast shadows, and only into the near cascades (far cascades' texels are wider than a blade).
      .flags = l <= 1u && s->grass_shadows ? 0u : EK_MESH_NO_SHADOW,
      .shadow_distance = l <= 1u ? EK_MIN(s->dense * 1.1f, 16.0f) : 0.0f,
    });
    s->blades_drawn += count * blades;
  }
  ek_temp_end(t);
}

static void demo_colors(demo_t *s) {
  // Linear albedos: dark roots, green tops, straw where it is tall and dry.
  ek_color_t root = EK_COLOR(22, 36, 10, 255), tip = EK_COLOR(92, 136, 36, 255), dry = EK_COLOR(178, 160, 80, 255);
  ek_color_t c[3] = { root, tip, dry };
  f32 *o[3] = { s->params.root, s->params.tip, s->params.dry };
  for (u32 i = 0; i < 3; i++) {
    ek_vec4_t l = ek_color_to_linear(c[i]);
    o[i][0] = l.x, o[i][1] = l.y, o[i][2] = l.z;
  }
  s->params.tip[3] = 0.55f; // translucency
  s->params.dry[3] = 0.42f; // roughness
}

// ---------------------------------------------------------------------------

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .width = 1280, .height = 720, .title = "ek 32 grass", .resizable = true })) {
    return NULL;
  }
  demo_t *s = EK_PUSH(ek_arena(e), demo_t);
  *s = (demo_t){
    .sun_height = 9.0f, .sun_turn = 20.0f, .wind = 0.35f, .wind_turn = 35.0f, .blade_height = 0.7f,
    .blade_width = 0.05f, .density = 56.0f, .dense = 14.0f, .reach = 160.0f, .fog = 6.0f, .exposure = 1.0f,
    .bloom = 0.5f, .grass_shadows = true, .tour = true, .panel = true,
  };
  demo_terrain(e, s);
  demo_colors(s);
  s->grass = ek_shader3d_load(e, "grass");
  s->terrain = ek_shader3d_load(e, "terrain");
  demo_bake_sky(e, s);
  f32 y = demo_ground(s, 0.0f, 40.0f);
  s->camera = (ek_camera3d_t){ .position = { 0.0f, y + 1.6f, 40.0f }, .target = { 0.0f, y + 1.2f, 0.0f }, .fov = 55.0f };
  return s;
}

static void demo_panel(ek_t *e, ek_ui_t *ui, demo_t *s) {
  ek_stats_t st = ek_stats(e);
  ek_ui_labelf(ui, "{:.0} fps   GPU {:.2} ms   render {:.2} ms", sp_fmt_float((f64)ek_fps(e)), sp_fmt_float((f64)st.gpu_ms),
               sp_fmt_float((f64)st.render_ms));
  u32 total_tiles = 0;
  for (u32 l = 0; l < GRASS_LEVELS; l++) total_tiles += s->tiles_drawn[l];
  ek_ui_labelf(ui, "{} blades   {} tiles ({} near)", sp_fmt_uint(s->blades_drawn), sp_fmt_uint(total_tiles),
               sp_fmt_uint(s->tiles_drawn[0]));
  EK_UI_FORM(ui, "light") {
    ek_ui_slider(ui, sp_str_lit("Sun height"), &s->sun_height, 1.0f, 70.0f);
    ek_ui_slider(ui, sp_str_lit("Sun direction"), &s->sun_turn, -180.0f, 180.0f);
    ek_ui_slider(ui, sp_str_lit("Fog (a km)"), &s->fog, 0.0f, 30.0f);
    ek_ui_slider(ui, sp_str_lit("Exposure"), &s->exposure, 0.3f, 3.0f);
    ek_ui_slider(ui, sp_str_lit("Bloom"), &s->bloom, 0.0f, 2.0f);
  }
  EK_UI_FORM(ui, "grass") {
    ek_ui_slider(ui, sp_str_lit("Wind"), &s->wind, 0.0f, 1.0f);
    ek_ui_slider(ui, sp_str_lit("Wind direction"), &s->wind_turn, -180.0f, 180.0f);
    ek_ui_slider(ui, sp_str_lit("Height"), &s->blade_height, 0.15f, 1.5f);
    ek_ui_slider(ui, sp_str_lit("Width"), &s->blade_width, 0.01f, 0.12f);
    ek_ui_slider(ui, sp_str_lit("Blades a m²"), &s->density, 4.0f, 80.0f);
    ek_ui_slider(ui, sp_str_lit("Full density to"), &s->dense, 4.0f, 40.0f);
    ek_ui_slider(ui, sp_str_lit("Reach"), &s->reach, 40.0f, 250.0f);
    EK_UI_FORM_ROW(ui, "Blades cast shadows") ek_ui_checkbox(ui, sp_str_lit("##shadows"), &s->grass_shadows);
    EK_UI_FORM_ROW(ui, "Tour") ek_ui_checkbox(ui, sp_str_lit("##tour"), &s->tour);
  }
}

// The tour: a slow walk round the meadow, looking out across it towards the sun.
static void demo_tour(demo_t *s, f32 dt) {
  s->tour_t += dt * 0.02f;
  f32 a = s->tour_t;
  f32 x = 46.0f * ek_sinf(a), z = 40.0f * ek_cosf(a * 0.8f);
  ek_vec3_t sun_to = ek_vec3_negate(demo_sun_dir(s));
  f32 y = demo_ground(s, x, z) + 1.5f + 0.4f * ek_sinf(a * 3.0f);
  ek_vec3_t look = ek_vec3_normalize((ek_vec3_t){ sun_to.x + 0.35f * ek_cosf(a * 1.3f), 0.0f, sun_to.z + 0.35f * ek_sinf(a * 1.1f) });
  s->camera.position = (ek_vec3_t){ x, y, z };
  s->camera.target = (ek_vec3_t){ x + look.x * 10.0f, y - 0.35f, z + look.z * 10.0f };
}

void ek_game_frame(ek_t *e, void *state) {
  demo_t *s = state;
  f32 dt = ek_frame_dt(e);
  s->time += dt;
  if (ek_absf(s->sun_height - s->baked_height) > 0.01f || ek_absf(s->sun_turn - s->baked_turn) > 0.01f) {
    if (!ek_mouse_down(e, EK_MOUSE_LEFT)) demo_bake_sky(e, s); // rebaked when the slider is let go
  }

  ek_draw_begin(e);
  ek_ui_t *ui = ek_ui(e);
  if (!ek_ui_wants_keyboard(ui)) {
    if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
    if (ek_key_pressed(e, EK_KEY_H)) s->panel = !s->panel;
    if (ek_key_pressed(e, EK_KEY_T)) s->tour = !s->tour;
  }
  if (!ek_ui_wants_mouse(ui) && ek_mouse_down(e, EK_MOUSE_RIGHT)) s->tour = false;
  if (s->tour) {
    demo_tour(s, dt);
  } else if (!ek_ui_wants_mouse(ui)) {
    ek_camera3d_fly(e, &s->camera, 6.0f);
  }
  // Never under the ground.
  f32 floor = demo_ground(s, s->camera.position.x, s->camera.position.z) + 0.3f;
  if (s->camera.position.y < floor) {
    s->camera.target.y += floor - s->camera.position.y;
    s->camera.position.y = floor;
  }

  ek_vec3_t sun = demo_sun_dir(s);
  f32 low = ek_clampf(1.0f - s->sun_height / 40.0f, 0.0f, 1.0f);
  ek_color_t sun_color = ek_color_mix(EK_COLOR(255, 244, 226, 255), EK_COLOR(255, 176, 104, 255), low);
  ek_scene3d_t look = {
    .environment = s->sky,
    .sky = true,
    .exposure = s->exposure,
    .shadow_distance = 70.0f,
    .shadow_softness = 0.08f,
    .bloom = s->bloom,
    .bloom_threshold = 1.4f,
    .vignette = 0.3f,
    .fog = s->fog * 0.001f,
    .fog_height = 22.0f,
    .fog_base = 0.0f,
    .fog_sun = 0.7f,
  };
  f32 aspect = (f32)ek_canvas_width(e) / (f32)EK_MAX(ek_canvas_height(e), 1u);
  EK_VIEW(e, .camera3d = &s->camera, .scene = &look) {
    ek_light_directional(e, sun, sun_color, 3.2f, true);
    // The grass first, near to far: the ground under it is then mostly hidden before it is shaded.
    demo_grass(e, s, aspect);
    if (s->terrain.v) {
      ek_draw_shader3d(e, s->terrain, &(ek_shader3d_draw_t){
        .vertices = (GRASS_N - 1u) * (GRASS_N - 1u) * 6u,
        .indices = s->ground_indices,
        .params = &s->params,
        .params_size = 8u * 16u,
        .buffers = { s->heights },
        .flags = EK_SHADER3D_CULL_BACK,
      });
    }
  }

  u32 ch = ek_canvas_height(e);
  ek_draw_text(e, s->grass.v && s->terrain.v ? "right drag: look   WASD: move   T: tour   H: panel   Esc: quit"
                                             : "the grass or terrain program didn't load: see the log",
               (ek_vec2_t){ 12, (f32)ch - 26.0f }, 14, EK_COLOR(235, 232, 220, 255));
  if (s->panel) {
    f32 width = 330.0f, right = (f32)ek_window(e).width / ek_ui_scale(ui);
    EK_UI_WINDOW(ui, "Grass", .pos = { right - width - 12.0f, 12.0f }, .width = width, .open = &s->panel) {
      demo_panel(e, ui, s);
    }
  }
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  demo_t *s = state;
  if (!s) return;
  ek_shader3d_unload(e, s->grass);
  ek_shader3d_unload(e, s->terrain);
  ek_buffer_unload(e, s->heights);
  ek_buffer_unload(e, s->ground_indices);
  for (u32 l = 0; l < GRASS_LEVELS; l++) ek_buffer_unload(e, s->blade_indices[l]);
  if (s->sky.v) ek_environment_unload(e, s->sky);
}
