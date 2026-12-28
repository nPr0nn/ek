// Sample 34's scenes (included by main.c). The world is 960 x 540 px, y down; angles in degrees here.

static obj_t *add_lamp(demo_t *s, f32 x, f32 y, f32 r, ek_color_t c, f32 power) {
  obj_t *o = obj_add(s, SHAPE_CIRCLE, MAT_LIGHT, x, y, 0, r, 0, 0, c);
  if (o) o->power = power;
  return o;
}

static obj_t *add_spot(demo_t *s, f32 x, f32 y, f32 r, f32 angle, f32 cone, ek_color_t c, f32 power) {
  obj_t *o = obj_add(s, SHAPE_CIRCLE, MAT_LIGHT, x, y, angle, r, 0, 0, c);
  if (o) o->power = power, o->cone = cone;
  return o;
}

static obj_t *add_box(demo_t *s, u8 material, f32 x, f32 y, f32 hw, f32 hh, f32 angle, ek_color_t c) {
  return obj_add(s, SHAPE_BOX, material, x, y, angle, hw, hh, EK_MIN(2.0f, EK_MIN(hw, hh)), c);
}

static obj_t *add_pillar(demo_t *s, f32 x, f32 y, f32 r, ek_color_t c) {
  return obj_add(s, SHAPE_CIRCLE, MAT_WALL, x, y, 0, r, 0, 0, c);
}

static obj_t *add_laser(demo_t *s, f32 x, f32 y, f32 angle, f32 beam, ek_color_t c, f32 power) {
  obj_t *o = obj_add(s, SHAPE_BOX, MAT_LASER, x, y, angle, 22.0f, EK_MAX(8.0f, beam * 0.5f + 3.0f), 3.0f, c);
  if (o) o->beam = beam, o->power = power;
  return o;
}

static obj_t *add_glass(demo_t *s, u8 shape, f32 x, f32 y, f32 angle, f32 s0, f32 s1, f32 ior, f32 dispersion) {
  obj_t *o = obj_add(s, shape, MAT_GLASS, x, y, angle, s0, s1, shape == SHAPE_BOX ? 2.0f : 0.0f, EK_COLOR(246, 250, 255, 255));
  if (o) o->ior = ior, o->dispersion = dispersion;
  return o;
}

static obj_t *add_filter(demo_t *s, u8 shape, f32 x, f32 y, f32 angle, f32 s0, f32 s1, ek_color_t c, f32 density) {
  obj_t *o = obj_add(s, shape, MAT_FILTER, x, y, angle, s0, s1, shape == SHAPE_BOX ? 2.0f : 0.0f, c);
  if (o) o->density = density;
  return o;
}

static void orbit(obj_t *o, f32 cx, f32 cy, f32 rate) {
  if (!o) return;
  f32 dx = o->x - cx, dy = o->y - cy;
  o->orbit[0] = cx, o->orbit[1] = cy, o->orbit[2] = ek_sqrtf(dx * dx + dy * dy), o->orbit[3] = rate;
  o->orbit[4] = ek_atan2f(dy, dx);
}

static void swing(obj_t *o, f32 amplitude_deg, f32 rate) {
  if (!o) return;
  o->swing[0] = o->angle, o->swing[1] = amplitude_deg * (EK_PI / 180.0f), o->swing[2] = rate;
}

// The room's four walls, which stay put.
static void add_room(demo_t *s, ek_color_t c) {
  const f32 t = 6.0f;
  obj_t *w[4] = {
    add_box(s, MAT_WALL, (f32)RC_W * 0.5f, t, (f32)RC_W * 0.5f, t, 0, c),
    add_box(s, MAT_WALL, (f32)RC_W * 0.5f, (f32)RC_H - t, (f32)RC_W * 0.5f, t, 0, c),
    add_box(s, MAT_WALL, t, (f32)RC_H * 0.5f, t, (f32)RC_H * 0.5f, 0, c),
    add_box(s, MAT_WALL, (f32)RC_W - t, (f32)RC_H * 0.5f, t, (f32)RC_H * 0.5f, 0, c),
  };
  for (u32 k = 0; k < 4; k++) {
    if (w[k]) w[k]->fixed = true, w[k]->size[2] = 0.0f;
  }
}

// Red, green and blue lamps circling pillars: where a pillar hides one lamp, the other two mix (cyan, magenta,
// yellow); where it hides two, the third's colour.
static void scene_colours(demo_t *s) {
  ek_color_t grey = EK_COLOR(150, 150, 158, 255), pale = EK_COLOR(215, 215, 220, 255);
  add_room(s, grey);
  const ek_color_t c[3] = { EK_COLOR(255, 45, 35, 255), EK_COLOR(40, 255, 70, 255), EK_COLOR(55, 95, 255, 255) };
  for (u32 k = 0; k < 3; k++) {
    f32 a = (f32)k * 2.0944f - 1.5708f;
    orbit(add_lamp(s, 480.0f + 200.0f * ek_cosf(a), 270.0f + 200.0f * ek_sinf(a), 12.0f, c[k], 7.0f), 480.0f, 270.0f, 0.25f);
  }
  add_pillar(s, 480, 270, 44, pale);
  for (u32 k = 0; k < 6; k++) {
    f32 a = (f32)k * 1.0472f;
    add_pillar(s, 480.0f + 105.0f * ek_cosf(a), 270.0f + 105.0f * ek_sinf(a), 13.0f, pale);
  }
  add_box(s, MAT_WALL, 120, 120, 50, 10, 35, pale);
  add_box(s, MAT_WALL, 840, 120, 50, 10, -35, pale);
  add_box(s, MAT_WALL, 120, 420, 50, 10, -35, pale);
  add_box(s, MAT_WALL, 840, 420, 50, 10, 35, pale);
  s->exposure = 1.1f;
  s->bounce = 0.6f;
}

// A floor plan with doorways: light comes round corners by bouncing off the walls, which tint it.
static void scene_rooms(demo_t *s) {
  ek_color_t wall = EK_COLOR(196, 188, 176, 255), red = EK_COLOR(220, 45, 35, 255), green = EK_COLOR(45, 190, 70, 255);
  add_room(s, wall);
  // Walls between the rooms, with gaps for doors.
  add_box(s, MAT_WALL, 340, 120, 4, 120, 0, wall);
  add_box(s, MAT_WALL, 340, 420, 4, 120, 0, wall);
  add_box(s, MAT_WALL, 640, 180, 4, 180, 0, wall);
  add_box(s, MAT_WALL, 640, 480, 4, 60, 0, green);
  add_box(s, MAT_WALL, 712, 270, 72, 4, 0, wall);
  add_box(s, MAT_WALL, 900, 270, 60, 4, 0, wall);
  add_box(s, MAT_WALL, 946, 405, 4, 128, 0, red);
  // The left room: a warm lamp over a table and chairs.
  add_lamp(s, 170, 330, 11, EK_COLOR(255, 170, 90, 255), 5.0f);
  add_box(s, MAT_WALL, 170, 220, 50, 24, 0, EK_COLOR(150, 110, 80, 255));
  add_pillar(s, 100, 220, 12, EK_COLOR(150, 110, 80, 255));
  add_pillar(s, 240, 220, 12, EK_COLOR(150, 110, 80, 255));
  add_box(s, MAT_WALL, 120, 470, 60, 18, 0, EK_COLOR(120, 120, 150, 255));
  // The hall: a spotlight from above onto a column.
  add_spot(s, 490, 34, 9, 90, 24, EK_COLOR(255, 240, 215, 255), 12.0f);
  add_pillar(s, 490, 330, 26, EK_COLOR(220, 220, 225, 255));
  add_box(s, MAT_WALL, 420, 470, 40, 8, 20, wall);
  // Top right: a cool lamp among crates.
  add_lamp(s, 800, 130, 10, EK_COLOR(120, 175, 255, 255), 5.0f);
  add_box(s, MAT_WALL, 720, 70, 22, 22, 12, EK_COLOR(160, 140, 110, 255));
  add_box(s, MAT_WALL, 890, 200, 26, 26, -20, EK_COLOR(160, 140, 110, 255));
  // Bottom right: a white lamp between a red wall and a green one.
  add_lamp(s, 790, 390, 9, EK_COLOR(255, 250, 240, 255), 5.0f);
  add_box(s, MAT_WALL, 820, 480, 34, 22, 18, EK_COLOR(235, 235, 235, 255));
  s->exposure = 1.0f;
  s->bounce = 1.0f;
}

// A bright lamp above a window of coloured panes: a shadow in each pane's colour. A second lamp under three turning
// discs (cyan, magenta, yellow): where two overlap, what both let through (blue, green, red); all three, dark.
static void scene_glass(demo_t *s) {
  ek_color_t grey = EK_COLOR(110, 110, 118, 255);
  add_room(s, grey);
  add_lamp(s, 480, 62, 16, EK_COLOR(255, 250, 240, 255), 8.0f);
  const ek_color_t panes[7] = {
    EK_COLOR(255, 40, 40, 255), EK_COLOR(255, 150, 30, 255), EK_COLOR(255, 240, 40, 255), EK_COLOR(50, 230, 70, 255),
    EK_COLOR(40, 220, 240, 255), EK_COLOR(50, 80, 255, 255), EK_COLOR(240, 60, 230, 255),
  };
  for (u32 k = 0; k < 7; k++) add_filter(s, SHAPE_BOX, 480.0f + ((f32)k - 3.0f) * 68.0f, 160, 0, 30, 5, panes[k], 1.6f);
  // Mullions between the panes.
  for (u32 k = 0; k < 8; k++) add_box(s, MAT_WALL, 480.0f + ((f32)k - 3.5f) * 68.0f, 160, 4, 9, 0, EK_COLOR(60, 60, 64, 255));
  add_pillar(s, 300, 330, 16, EK_COLOR(200, 200, 205, 255));
  add_pillar(s, 560, 400, 16, EK_COLOR(200, 200, 205, 255));
  f32 cx = 810.0f, cy = 360.0f;
  const ek_color_t cmy[3] = { EK_COLOR(30, 255, 255, 255), EK_COLOR(255, 30, 255, 255), EK_COLOR(255, 255, 30, 255) };
  for (u32 k = 0; k < 3; k++) {
    f32 a = (f32)k * 2.0944f - 1.5708f;
    orbit(add_filter(s, SHAPE_CIRCLE, cx + 30.0f * ek_cosf(a), cy + 30.0f * ek_sinf(a), 0, 42, 0, cmy[k], 1.6f), cx, cy, 0.3f);
  }
  add_lamp(s, 810, 480, 9, EK_COLOR(255, 245, 230, 255), 7.0f);
  s->exposure = 1.0f;
  s->bounce = 0.5f;
}

// A white laser through a turning prism: blue bends most, so the beam fans into a rainbow on the white screen. A lamp
// shines through a second prism (coloured fringes), and a red laser through a glass block (shifted, part reflected).
static void scene_prism(demo_t *s) {
  ek_color_t dark = EK_COLOR(70, 70, 76, 255);
  add_room(s, dark);
  add_box(s, MAT_WALL, 925, 270, 6, 230, 0, EK_COLOR(240, 240, 240, 255));
  add_laser(s, 110, 300, 0, 5, EK_COLOR(255, 255, 255, 255), 2.5f);
  swing(add_glass(s, SHAPE_TRIANGLE, 430, 290, 0, 80, 0, 1.52f, 0.045f), 10.0f, 0.35f);
  add_lamp(s, 150, 470, 8, EK_COLOR(255, 250, 240, 255), 4.0f);
  add_glass(s, SHAPE_TRIANGLE, 330, 455, 30, 42, 0, 1.55f, 0.06f);
  add_laser(s, 560, 60, 25, 4, EK_COLOR(255, 40, 30, 255), 2.5f);
  add_glass(s, SHAPE_BOX, 720, 150, 20, 70, 26, 1.5f, 0.0f);
  s->exposure = 1.5f;
  s->bounce = 0.8f;
}

// A lamp inside a ring mirror: the reflections crowd onto a cardioid. A lens focuses a wide beam; a glass ball
// focuses a lamp.
static void scene_caustics(demo_t *s) {
  ek_color_t dark = EK_COLOR(80, 80, 86, 255);
  add_room(s, dark);
  obj_add(s, SHAPE_ARC, MAT_MIRROR, 260, 270, 180, 175, 3, 170.0f * (EK_PI / 180.0f), EK_COLOR(215, 215, 222, 255));
  orbit(add_lamp(s, 260.0f - 150.0f, 270.0f, 6, EK_COLOR(255, 236, 200, 255), 6.0f), 260.0f, 270.0f, 0.15f);
  obj_t *beam = add_laser(s, 620, 24, 90, 150, EK_COLOR(255, 246, 228, 255), 0.6f);
  if (beam) beam->size[0] = 8.0f;
  add_glass(s, SHAPE_LENS, 620, 200, 90, 20, 85, 1.5f, 0.008f);
  add_glass(s, SHAPE_CIRCLE, 860, 330, 0, 46, 0, 1.5f, 0.008f);
  add_lamp(s, 860, 150, 7, EK_COLOR(200, 220, 255, 255), 8.0f);
  s->exposure = 1.5f;
  s->bounce = 0.5f;
}

// No room: rays that leave the world see the sky (bluer up, warmer down to the horizon) and a sun that swings low.
static void scene_skyline(demo_t *s) {
  s->sky = true;
  s->zenith[0] = 0.10f, s->zenith[1] = 0.22f, s->zenith[2] = 0.60f;
  s->horizon[0] = 0.85f, s->horizon[1] = 0.50f, s->horizon[2] = 0.28f;
  s->ground = 0.01f;
  s->sun_color[0] = 1.0f, s->sun_color[1] = 0.72f, s->sun_color[2] = 0.42f;
  s->sun_power = 160.0f;
  s->sun_radius = 3.0f;
  s->sun_angle = -45.0f;
  s->sun_swing[0] = 30.0f, s->sun_swing[1] = 0.2f;
  s->floor_style = 1.0f;
  obj_t *ground = add_box(s, MAT_WALL, 480, 528, 482, 22, 0, EK_COLOR(85, 75, 66, 255));
  if (ground) ground->fixed = true, ground->size[2] = 0.0f;
  const f32 x[7] = { 80, 205, 330, 465, 590, 728, 862 }, hw[7] = { 50, 42, 52, 34, 58, 46, 66 };
  const f32 hgt[7] = { 210, 320, 150, 390, 240, 300, 180 };
  const ek_color_t c[7] = {
    EK_COLOR(130, 120, 115, 255), EK_COLOR(110, 115, 125, 255), EK_COLOR(140, 125, 110, 255), EK_COLOR(120, 125, 135, 255),
    EK_COLOR(135, 120, 120, 255), EK_COLOR(115, 120, 118, 255), EK_COLOR(140, 132, 120, 255),
  };
  for (u32 k = 0; k < 7; k++) add_box(s, MAT_WALL, x[k], 506.0f - hgt[k] * 0.5f, hw[k], hgt[k] * 0.5f, 0, c[k]);
  // Street lamps on posts, and trees.
  const f32 lamps[3] = { 142, 528, 795 };
  for (u32 k = 0; k < 3; k++) {
    obj_add(s, SHAPE_CAPSULE, MAT_WALL, lamps[k], 482, 90, 22, 2, 0, EK_COLOR(50, 50, 55, 255));
    add_lamp(s, lamps[k], 456, 5, EK_COLOR(255, 185, 100, 255), 14.0f);
  }
  const f32 trees[2] = { 268, 660 };
  for (u32 k = 0; k < 2; k++) {
    obj_add(s, SHAPE_CAPSULE, MAT_WALL, trees[k], 488, 90, 18, 4, 0, EK_COLOR(70, 50, 35, 255));
    add_pillar(s, trees[k], 452, 22, EK_COLOR(50, 95, 45, 255));
  }
  s->exposure = 0.55f;
  s->bounce = 0.8f;
}

// Fog that scatters: colour is how much of the light it sends on.
static obj_t *add_fog(demo_t *s, u8 shape, f32 x, f32 y, f32 s0, f32 s1, ek_color_t c, f32 density, f32 soft) {
  obj_t *o = obj_add(s, shape, MAT_FOG, x, y, 0, s0, s1, 0, c);
  if (o) o->density = density, o->soft = soft, o->power = 0.0f;
  return o;
}

// A misty hall: a lamp behind a row of slats throws shafts across it, a second one circles a pillar, and a cloud of
// glowing gas lights the wall beside it.
static void scene_fog(demo_t *s) {
  ek_color_t stone = EK_COLOR(140, 140, 150, 255);
  add_room(s, stone);
  obj_t *mist = add_fog(s, SHAPE_BOX, 480, 270, 470, 260, EK_COLOR(228, 234, 242, 255), 0.0035f, 30.0f);
  if (mist) mist->fixed = true;
  add_lamp(s, 90, 270, 13, EK_COLOR(255, 214, 150, 255), 14.0f);
  for (u32 k = 0; k < 9; k++) add_box(s, MAT_WALL, 190, 78.0f + (f32)k * 48.0f, 6, 15, 0, stone);
  add_box(s, MAT_WALL, 190, 24, 6, 14, 0, stone);
  add_box(s, MAT_WALL, 190, 516, 6, 14, 0, stone);
  orbit(add_lamp(s, 560, 150, 8, EK_COLOR(90, 150, 255, 255), 9.0f), 560.0f, 270.0f, 0.3f);
  add_pillar(s, 560, 270, 34, EK_COLOR(190, 190, 200, 255));
  add_pillar(s, 400, 400, 12, stone);
  obj_t *gas = add_fog(s, SHAPE_CIRCLE, 800, 400, 84, 0, EK_COLOR(255, 110, 60, 255), 0.02f, 84.0f);
  if (gas) gas->power = 1.3f;
  add_box(s, MAT_WALL, 880, 400, 6, 70, 0, EK_COLOR(225, 225, 225, 255));
  add_box(s, MAT_WALL, 770, 130, 46, 8, 30, stone);
  s->exposure = 1.2f;
  s->bounce = 0.8f;
}

// Smoke off a bed of embers, drifting past a lamp that shines through its gaps.
static void scene_smoke(demo_t *s) {
  ek_color_t dark = EK_COLOR(95, 90, 92, 255);
  add_room(s, dark);
  obj_t *plume = add_fog(s, SHAPE_CAPSULE, 430, 270, 170, 120, EK_COLOR(226, 228, 234, 255), 0.013f, 90.0f);
  if (plume) plume->angle = 90.0f * (EK_PI / 180.0f), plume->smoke = 1.0f;
  for (u32 k = 0; k < 7; k++) {
    f32 x = 340.0f + (f32)k * 30.0f;
    add_lamp(s, x, 492.0f + (k & 1 ? 6.0f : 0.0f), 7.0f + (f32)(k % 3u), EK_COLOR(255, 92, 28, 255), 7.0f);
  }
  add_box(s, MAT_WALL, 430, 516, 130, 8, 0, EK_COLOR(60, 52, 50, 255));
  add_lamp(s, 700, 150, 14, EK_COLOR(190, 214, 255, 255), 12.0f);
  add_pillar(s, 640, 330, 16, dark);
  add_box(s, MAT_WALL, 160, 200, 8, 60, 12, EK_COLOR(200, 200, 205, 255));
  add_box(s, MAT_WALL, 820, 420, 60, 10, -20, dark);
  s->exposure = 1.1f;
  s->bounce = 0.6f;
}

// A camera obscura: only a narrow ray from each lamp gets through the hole, so the far wall shows them in the other
// order.
static void scene_pinhole(demo_t *s) {
  add_room(s, EK_COLOR(40, 40, 44, 255));
  const ek_color_t c[7] = {
    EK_COLOR(255, 40, 40, 255), EK_COLOR(255, 140, 30, 255), EK_COLOR(250, 230, 50, 255), EK_COLOR(50, 230, 80, 255),
    EK_COLOR(40, 215, 235, 255), EK_COLOR(60, 90, 255, 255), EK_COLOR(190, 70, 255, 255),
  };
  for (u32 k = 0; k < 7; k++) add_lamp(s, 130, 270.0f + ((f32)k - 3.0f) * 44.0f, 15, c[k], 8.0f);
  add_box(s, MAT_WALL, 440, 134, 8, 124, 0, EK_COLOR(60, 60, 66, 255));
  add_box(s, MAT_WALL, 440, 406, 8, 124, 0, EK_COLOR(60, 60, 66, 255));
  obj_t *haze = add_fog(s, SHAPE_BOX, 690, 270, 238, 258, EK_COLOR(235, 235, 240, 255), 0.0012f, 20.0f);
  if (haze) haze->fixed = true;
  add_box(s, MAT_WALL, 940, 270, 8, 250, 0, EK_COLOR(240, 240, 240, 255));
  s->exposure = 3.0f;
  s->bounce = 0.8f;
}

// Two dichroic mirrors take a white beam apart (the first keeps red and sends the rest up, the second splits that into
// green and blue); below, a beam enters between two half mirrors and leaks out a little at every turn.
static void scene_splitters(demo_t *s) {
  ek_color_t dark = EK_COLOR(70, 70, 76, 255), screen = EK_COLOR(235, 235, 235, 255);
  add_room(s, dark);
  add_laser(s, 70, 230, 0, 12, EK_COLOR(255, 255, 255, 255), 2.2f);
  obj_add(s, SHAPE_BOX, MAT_SPLITTER, 330, 230, -45, 44, 2, 0, EK_COLOR(255, 12, 12, 255));
  obj_add(s, SHAPE_BOX, MAT_SPLITTER, 330, 95, 45, 44, 2, 0, EK_COLOR(40, 40, 255, 255));
  add_box(s, MAT_WALL, 560, 230, 5, 40, 0, screen);
  add_box(s, MAT_WALL, 60, 95, 5, 40, 0, screen);
  add_box(s, MAT_WALL, 330, 26, 40, 5, 0, screen);
  add_laser(s, 120, 428, -38, 8, EK_COLOR(90, 255, 130, 255), 2.2f);
  obj_add(s, SHAPE_BOX, MAT_SPLITTER, 460, 345, 0, 260, 2, 0, EK_COLOR(120, 120, 120, 255));
  obj_add(s, SHAPE_BOX, MAT_MIRROR, 470, 440, 0, 220, 2.5f, 0, EK_COLOR(240, 240, 244, 255));
  add_lamp(s, 790, 400, 9, EK_COLOR(255, 225, 190, 255), 6.0f);
  obj_add(s, SHAPE_ARC, MAT_SPLITTER, 790, 400, 180, 90, 2, 60.0f * (EK_PI / 180.0f), EK_COLOR(188, 188, 188, 255));
  swing(add_box(s, MAT_WALL, 800, 150, 60, 6, 20, screen), 25.0f, 0.4f);
  s->exposure = 1.5f;
  s->bounce = 0.7f;
}

// A ring of glass balls round a lamp, each throwing its focus outwards, every other one splitting the colours; a bar of
// glass a beam can't leave from inside.
static void scene_beads(demo_t *s) {
  add_room(s, EK_COLOR(80, 80, 86, 255));
  add_lamp(s, 300, 270, 7, EK_COLOR(255, 240, 214, 255), 10.0f);
  for (u32 k = 0; k < 12; k++) {
    f32 a = (f32)k * (EK_PI / 6.0f);
    obj_t *o = add_glass(s, SHAPE_CIRCLE, 300.0f + 120.0f * ek_cosf(a), 270.0f + 120.0f * ek_sinf(a), 0, 22, 0, 1.6f, k & 1 ? 0.04f : 0.0f);
    if (o) orbit(o, 300.0f, 270.0f, 0.08f);
  }
  add_glass(s, SHAPE_BOX, 745, 270, 90, 190, 24, 1.5f, 0.0f);
  add_laser(s, 706, 505, -60, 7, EK_COLOR(110, 190, 255, 255), 2.4f);
  add_glass(s, SHAPE_LENS, 880, 150, 90, 14, 50, 1.5f, 0.02f);
  add_lamp(s, 880, 60, 6, EK_COLOR(255, 170, 120, 255), 8.0f);
  s->exposure = 1.5f;
  s->bounce = 0.5f;
}

// --check's furnace: the edges glow, so does everything in between, all at 0.7. Every ray ends on 0.7 whatever is in
// its way, so every cell has to read 0.7: a solver whose weights don't add up shows it here.
static void scene_furnace(demo_t *s) {
  ek_color_t white = EK_COLOR(255, 255, 255, 255);
  const f32 at[4][4] = { { 480, 6, 480, 6 }, { 480, 534, 480, 6 }, { 6, 270, 6, 270 }, { 954, 270, 6, 270 } };
  for (u32 k = 0; k < 4; k++) {
    obj_t *o = obj_add(s, SHAPE_BOX, MAT_LIGHT, at[k][0], at[k][1], 0, at[k][2], at[k][3], 0, white);
    if (o) o->power = 0.7f;
  }
  add_lamp(s, 300, 200, 30, white, 0.7f);
  add_lamp(s, 301, 340, 1.5f, white, 0.7f);
  obj_t *bar = obj_add(s, SHAPE_BOX, MAT_LIGHT, 520, 300, 33, 90, 1, 0, white);
  if (bar) bar->power = 0.7f;
  for (u32 k = 0; k < 3; k++) {
    obj_t *f = add_fog(s, SHAPE_CIRCLE, 640.0f + (f32)k * 100.0f, 180.0f + (f32)k * 90.0f, 90, 0, white, 0.004f * (f32)(1u << (3u * k)), 4.0f);
    if (f) f->power = 0.7f;
  }
  s->bounce = 0.0f;
}

static void (*const scene_builders[SCENE_ALL])(demo_t *s) = {
  scene_colours, scene_rooms, scene_glass, scene_prism, scene_caustics, scene_skyline, scene_fog, scene_smoke,
  scene_pinhole, scene_splitters, scene_beads, scene_furnace,
};
