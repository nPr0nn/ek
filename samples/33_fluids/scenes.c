// Sample 33's scenes: each one's map (the static kinds), where its water starts, its pipe or inflow, its settings and
// the bodies it starts with. Included by main.c after its types.

// ---------------------------------------------------------------------------
// Drawing the map

static void demo_set(demo_t *s, s32 x, s32 y, u8 kind) {
  if (x < 0 || y < 0 || x >= (s32)FL_W || y >= (s32)FL_H) return;
  s->kinds[(u32)y * FL_W + (u32)x] = kind;
}

static void demo_rect(demo_t *s, s32 x0, s32 y0, s32 x1, s32 y1, u8 kind) {
  for (s32 y = y0; y < y1; y++) {
    for (s32 x = x0; x < x1; x++) demo_set(s, x, y, kind);
  }
}

static void demo_disc(demo_t *s, f32 cx, f32 cy, f32 r, u8 kind) {
  for (s32 y = (s32)(cy - r) - 1; y <= (s32)(cy + r) + 1; y++) {
    for (s32 x = (s32)(cx - r) - 1; x <= (s32)(cx + r) + 1; x++) {
      f32 dx = (f32)x + 0.5f - cx, dy = (f32)y + 0.5f - cy;
      if (dx * dx + dy * dy <= r * r) demo_set(s, x, y, kind);
    }
  }
}

// A rough box of rock: floor near floor_y and ceiling near ceil_y (noise), walls at the sides.
static void demo_shell(demo_t *s, u32 seed, f32 floor_y, f32 ceil_y) {
  ek_noise_pattern_t rough = { .kind = EK_NOISE_GRADIENT, .seed = seed, .octaves = 3 };
  for (u32 y = 0; y < FL_H; y++) {
    for (u32 x = 0; x < FL_W; x++) {
      f32 n = ek_noise_2d(&rough, (f32)x / 14.0f, (f32)y / 14.0f);
      f32 bottom = floor_y + 3.0f * ek_noise_2d(&rough, (f32)x / 23.0f, 7.0f);
      f32 top = ceil_y + 3.0f * ek_noise_2d(&rough, (f32)x / 19.0f, 3.0f);
      f32 wall = 4.0f + 1.5f * n;
      bool rock = (f32)y >= bottom || (f32)y < top || (f32)x < wall || (f32)x >= (f32)FL_W - wall;
      s->kinds[y * FL_W + x] = rock ? CELL_ROCK : CELL_AIR;
    }
  }
}

// The grid's edges are rock (nothing leaves) but for the cells already open to the sky, and the pipe.
static void demo_edges(demo_t *s) {
  for (u32 x = 0; x < FL_W; x++) {
    u8 *top = &s->kinds[x], *bottom = &s->kinds[(FL_H - 1u) * FL_W + x];
    if (*top != CELL_PIPE && *top != CELL_SKY) *top = CELL_ROCK;
    if (*bottom != CELL_SKY) *bottom = CELL_ROCK;
  }
  for (u32 y = 0; y < FL_H; y++) {
    u8 *left = &s->kinds[y * FL_W], *right = &s->kinds[y * FL_W + FL_W - 1u];
    if (*left != CELL_SKY) *left = CELL_ROCK;
    if (*right != CELL_SKY) *right = CELL_ROCK;
  }
}

static void demo_stalactites(demo_t *s, const f32 (*tips)[3], u32 count) {
  for (u32 t = 0; t < count; t++) {
    for (s32 y = 0; y < (s32)tips[t][2]; y++) {
      f32 half = 4.0f * (1.0f - (f32)y / tips[t][2]);
      demo_rect(s, (s32)(tips[t][0] - half), (s32)tips[t][1] + y, (s32)(tips[t][0] + half) + 1, (s32)tips[t][1] + y + 1, CELL_ROCK);
    }
  }
}

static void demo_water(demo_t *s, f32 x0, f32 y0, f32 x1, f32 y1) {
  if (s->water_count >= 4u) return;
  f32 *r = s->water[s->water_count++];
  r[0] = x0, r[1] = y0, r[2] = x1, r[3] = y1;
}

static void demo_start_body(demo_t *s, u32 material, f32 x, f32 y, f32 angle) {
  if (s->start_count >= FL_MAX_BODIES) return;
  s->start[s->start_count++] = (body_start_t){ material, x, y, angle };
}

// What every scene starts from before setting its own.
static void scene_defaults(demo_t *s) {
  EK_MEM_ZERO(s->kinds, sizeof(s->kinds));
  s->water_count = 0;
  s->grid_only = false;
  s->start_count = 0;
  s->substance = SUBSTANCE_WATER;
  s->style = STYLE_WATER;
  s->pipe = false;
  s->pipe_rect[0] = FL_W * 0.5f, s->pipe_rect[1] = 22.0f, s->pipe_rect[2] = 3.5f, s->pipe_rect[3] = 1.5f;
  s->pipe_vel[0] = 0.0f, s->pipe_vel[1] = 70.0f;
  s->gravity = 250.0f;
  s->buoyancy = 160.0f, s->smoke_weight = 6.0f, s->confine = 3.0f, s->cooling = 0.5f;
  s->burn = 5.0f, s->heat = 1.6f, s->ignite = 0.25f, s->soot = 0.5f;
  s->thin = 0.12f, s->emit = 3.0f, s->pour_fuel = false, s->temp_scale = 1.2f, s->vent_speed = 40.0f;
  s->dam_particles = 12000;
}

// ---------------------------------------------------------------------------
// The scenes

// A cave of rock with a rough floor and ceiling, a floating block water passes under (two vessels that level), a
// ledge, a cup that overflows, stalactites, and the pipe in the ceiling. The water starts as a dam on the left.
static void scene_cave(demo_t *s) {
  demo_shell(s, 33u, 172.0f, 5.0f);
  demo_rect(s, 200, 92, 250, 154, CELL_ROCK);
  demo_disc(s, 225.0f, 92.0f, 25.0f, CELL_ROCK);
  demo_rect(s, 112, 66, 156, 72, CELL_ROCK);
  demo_disc(s, 112.0f, 69.0f, 3.0f, CELL_ROCK);
  demo_disc(s, 156.0f, 69.0f, 3.0f, CELL_ROCK);
  demo_rect(s, 268, 58, 304, 62, CELL_ROCK);
  demo_rect(s, 268, 44, 272, 62, CELL_ROCK);
  demo_rect(s, 300, 50, 304, 62, CELL_ROCK);
  const f32 tips[4][3] = { { 150.0f, 6.0f, 16.0f }, { 178.0f, 6.0f, 10.0f }, { 290.0f, 6.0f, 14.0f }, { 110.0f, 6.0f, 9.0f } };
  demo_stalactites(s, tips, 4);
  demo_rect(s, 276, 150, 316, 180, CELL_ROCK);
  demo_rect(s, 58, 0, 69, 20, CELL_PIPE);
  demo_rect(s, 56, 0, 71, 3, CELL_PIPE);
  demo_edges(s);
  demo_water(s, 6.0f, 62.0f, 96.0f, 172.0f);
  s->pipe = true;
  s->pipe_rect[0] = 63.0f;
}

// A flooded harbour: a beach sloping into the water on the left, a stone quay on the right with crates stacked on it,
// and things afloat: crates, barrels and planks (lighter than water), stone balls (heavier), a boat. Some drop in.
static void scene_harbor(demo_t *s) {
  demo_shell(s, 7u, 174.0f, 4.0f);
  for (s32 x = 0; x < 90; x++) { // the beach
    f32 top = 118.0f + (f32)x * (54.0f / 90.0f);
    demo_rect(s, x, (s32)top, x + 1, (s32)FL_H, CELL_ROCK);
  }
  demo_rect(s, 262, 100, 320, 180, CELL_ROCK); // the quay
  demo_rect(s, 256, 100, 262, 106, CELL_ROCK);
  demo_rect(s, 296, 92, 302, 100, CELL_ROCK); // a bollard
  const f32 tips[3][3] = { { 140.0f, 4.0f, 12.0f }, { 200.0f, 4.0f, 8.0f }, { 60.0f, 4.0f, 10.0f } };
  demo_stalactites(s, tips, 3);
  demo_rect(s, 226, 0, 237, 18, CELL_PIPE);
  demo_rect(s, 224, 0, 239, 3, CELL_PIPE);
  demo_edges(s);
  demo_water(s, 0.0f, 112.0f, (f32)FL_W, (f32)FL_H);
  s->pipe_rect[0] = 231.0f, s->pipe_rect[1] = 20.0f;
  s->grid_only = true;
  s->dam_particles = 16000;
  demo_start_body(s, MAT_HULL, 160.0f, 104.0f, 0.0f);
  demo_start_body(s, MAT_CRATE, 166.0f, 96.0f, 0.0f); // in the boat
  demo_start_body(s, MAT_CRATE, 276.0f, 91.0f, 0.0f); // on the quay
  demo_start_body(s, MAT_CRATE, 280.0f, 74.0f, 0.1f);
  demo_start_body(s, MAT_BARREL, 312.0f, 93.0f, 0.0f);
  demo_start_body(s, MAT_PLANK, 70.0f, 112.0f, 0.1f); // afloat
  demo_start_body(s, MAT_CRATE, 104.0f, 108.0f, 0.2f);
  demo_start_body(s, MAT_BARREL, 202.0f, 110.0f, 0.0f);
  demo_start_body(s, MAT_CRATE, 228.0f, 106.0f, -0.1f);
  demo_start_body(s, MAT_BARREL, 250.0f, 110.0f, 0.0f);
  demo_start_body(s, MAT_STONE, 40.0f, 50.0f, 0.0f); // falling in
  demo_start_body(s, MAT_STONE, 122.0f, 30.0f, 0.0f);
  demo_start_body(s, MAT_PLANK, 216.0f, 40.0f, -0.4f);
}

// A ruined hall: vents in the floor breathing smoke, pillars and a beam it curls round, holes in the roof it leaves by.
static void scene_smoke(demo_t *s) {
  demo_shell(s, 21u, 172.0f, 8.0f);
  const s32 holes[3][2] = { { 36, 74 }, { 150, 176 }, { 246, 292 } };
  for (u32 k = 0; k < 3; k++) demo_rect(s, holes[k][0], 0, holes[k][1], 12, CELL_SKY);
  const s32 pillars[3] = { 100, 210, 290 };
  for (u32 k = 0; k < 3; k++) {
    demo_rect(s, pillars[k] - 5, 96, pillars[k] + 5, 180, CELL_ROCK);
    demo_rect(s, pillars[k] - 8, 92, pillars[k] + 8, 97, CELL_ROCK);
  }
  demo_rect(s, 120, 58, 236, 63, CELL_ROCK); // the beam
  demo_disc(s, 178.0f, 63.0f, 6.0f, CELL_ROCK);
  demo_rect(s, 4, 110, 40, 114, CELL_ROCK); // a shelf
  const s32 vents[4] = { 40, 150, 250, 316 - 24 };
  for (u32 k = 0; k < 4; k++) demo_rect(s, vents[k], 168, vents[k] + 12, 180, CELL_VENT);
  demo_edges(s);
  s->substance = SUBSTANCE_GAS;
  s->style = STYLE_SMOKE;
  s->cooling = 0.35f;
  s->thin = 0.08f;
  s->emit = 7.0f;
  s->vent_speed = 50.0f;
}

// Braziers burning: fuel from burners turning to heat and soot, flames licking a lintel, a torch on the wall, the
// smoke out through a chimney. The mouse breathes fire (fuel that lights).
static void scene_fire(demo_t *s) {
  demo_shell(s, 5u, 172.0f, 6.0f);
  demo_rect(s, 140, 0, 180, 10, CELL_SKY); // the chimney
  demo_rect(s, 132, 10, 140, 40, CELL_ROCK);
  demo_rect(s, 180, 10, 188, 40, CELL_ROCK);
  demo_rect(s, 40, 70, 120, 75, CELL_ROCK); // lintels
  demo_rect(s, 200, 70, 280, 75, CELL_ROCK);
  const s32 braziers[3][2] = { { 60, 14 }, { 152, 18 }, { 250, 14 } };
  for (u32 k = 0; k < 3; k++) {
    s32 x = braziers[k][0], wide = braziers[k][1];
    demo_rect(s, x + wide / 2 - 3, 150, x + wide / 2 + 3, 180, CELL_ROCK); // the stand
    demo_rect(s, x - 2, 146, x + wide + 2, 150, CELL_BURNER);
    demo_rect(s, x - 2, 140, x, 146, CELL_ROCK);
    demo_rect(s, x + wide, 140, x + wide + 2, 146, CELL_ROCK);
    demo_rect(s, x, 144, x + wide, 146, CELL_BURNER);
  }
  demo_rect(s, 6, 104, 18, 108, CELL_ROCK); // the torch's bracket
  demo_rect(s, 12, 100, 18, 104, CELL_BURNER);
  demo_rect(s, 302, 104, 314, 108, CELL_ROCK);
  demo_rect(s, 302, 100, 308, 104, CELL_BURNER);
  demo_edges(s);
  s->substance = SUBSTANCE_GAS;
  s->style = STYLE_FIRE;
  s->pour_fuel = true;
  s->emit = 4.0f;
  s->buoyancy = 200.0f;
  s->cooling = 0.9f;
  s->thin = 0.25f;
  s->confine = 4.0f;
  s->vent_speed = 25.0f;
}

// A wind tunnel: air in from the left in stripes of dye, out on the right, past a cylinder that sheds vortices (a
// Kármán street), a square and a wing. Build more in its way.
static void scene_wind(demo_t *s) {
  for (u32 y = 0; y < FL_H; y++) {
    for (u32 x = 0; x < FL_W; x++) {
      bool wall = y < 16u || y >= FL_H - 16u;
      bool end = x < 4u || x >= FL_W - 4u;
      s->kinds[y * FL_W + x] = wall ? CELL_ROCK : (end ? CELL_SKY : CELL_AIR);
    }
  }
  demo_disc(s, 70.0f, 88.0f, 11.0f, CELL_ROCK);
  demo_rect(s, 170, 44, 184, 58, CELL_ROCK);
  for (s32 x = 0; x < 50; x++) { // a wing, tilted
    f32 t = (f32)x / 50.0f, thick = 7.0f * ek_sqrtf(t) * (1.0f - t) + 1.0f;
    f32 y = 128.0f - t * 8.0f;
    demo_rect(s, 200 + x, (s32)(y - thick), 201 + x, (s32)(y + thick * 0.5f) + 1, CELL_ROCK);
  }
  s->substance = SUBSTANCE_GAS;
  s->style = STYLE_WIND;
  s->pipe = true;
  s->pipe_rect[0] = 2.0f, s->pipe_rect[1] = (f32)FL_H * 0.5f, s->pipe_rect[2] = 2.0f, s->pipe_rect[3] = (f32)FL_H * 0.5f - 16.0f;
  s->pipe_vel[0] = 80.0f, s->pipe_vel[1] = 0.0f;
  s->buoyancy = 0.0f, s->smoke_weight = 0.0f, s->cooling = 0.0f, s->thin = 0.0f, s->confine = 2.0f;
}

static const scene_def_t demo_scenes[SCENE_COUNT] = {
  { "Cave", scene_cave },
  { "Harbor", scene_harbor },
  { "Smoke", scene_smoke },
  { "Fire", scene_fire },
  { "Wind", scene_wind },
};
