// Sample 09: the 2D renderer under load. N textured sprites bounce around
// the window under gravity; each frame every lane moves and draws a share
// (ek_lane_assist). Run with EK_PERF=1 to see where the time goes.
//
//   Up / Down    double / halve the count (1k .. 4M; starts at 500k)
//   Y            sort by depth (y): every frame pays the radix sort
//   T            textures, interleaved: one (batches as long as they go), four, 64
//                (past what a batch binds at once without bindless textures)
//   R            rotate every sprite (ek_draw_texture_pro)
//   S            2x2 sprites instead of 16x16: the GPU's fill rate out of the way,
//                to measure the CPU side
//   X            text: each sprite becomes a short label ("ek 12"), shaped,
//                looked up in the glyph atlas and recorded on every lane; the
//                first 250k only (~975k glyphs: what a frame's memory holds)
//   H            hide the panel (benchmarks do: stress_bench.sh)
//   Esc          quit
//
// A dev UI panel (ek_ui's default skin) shows the count, the modes as check
// boxes and the engine's numbers (ek_stats).
//
// For numbers: EK_HEADLESS=1 EK_PERF=1 and an input script (tests/automation/09_stress.ekin).
#include "ek.h"

#define STRESS_MAX (4u << 20)
#define STRESS_PER_TASK 8192u
#define STRESS_SIZE 16u
#define STRESS_TEXTURES 64u
#define STRESS_LABELS 250000u // text mode: ~3.9 glyphs each, ~975k glyphs; a frame holds ~1.2M sprites

typedef struct {
  f32 x, y, vx, vy;
} stress_sprite_t;

typedef struct {
  ek_texture_t textures[STRESS_TEXTURES];
  stress_sprite_t *sprites;
  u32 count;
  u32 texture_count; // 1, 4 or STRESS_TEXTURES, interleaved
  bool depth, rotate, tiny, text;
  bool panel;
  f32 dt, width, height, time;
} stress_t;

typedef struct {
  ek_t *e;
  stress_t *s;
} stress_task_t;

static void stress_spawn(stress_t *s, u32 from, u32 to) {
  for (u32 i = from; i < to; i++) {
    s->sprites[i] = (stress_sprite_t){
      .x = ek_hash_rand_f32(1, i) * (s->width - (f32)STRESS_SIZE),
      .y = ek_hash_rand_f32(2, i) * s->height * 0.5f,
      .vx = (ek_hash_rand_f32(3, i) - 0.5f) * 400.0f,
      .vy = (ek_hash_rand_f32(4, i) - 0.5f) * 400.0f,
    };
  }
}

static void stress_block(void *ctx, u64 block) {
  stress_task_t *task = ctx;
  stress_t *s = task->s;
  ek_t *e = task->e;
  u64 end = EK_MIN((block + 1u) * STRESS_PER_TASK, (u64)s->count);
  f32 size = s->tiny ? 2.0f : (f32)STRESS_SIZE, half = size * 0.5f;
  f32 maxx = s->width - size, maxy = s->height - size;
  const ek_rect_t src = { 0, 0, STRESS_SIZE, STRESS_SIZE };
  for (u64 i = block * STRESS_PER_TASK; i < end; i++) {
    stress_sprite_t *p = &s->sprites[i];
    p->vy += 600.0f * s->dt;
    p->x += p->vx * s->dt;
    p->y += p->vy * s->dt;
    if (p->x < 0.0f) { p->x = 0.0f; p->vx = -p->vx; }
    if (p->x > maxx) { p->x = maxx; p->vx = -p->vx; }
    if (p->y > maxy) { p->y = maxy; p->vy = -p->vy * 0.95f; }
    if (p->y < 0.0f) { p->y = 0.0f; p->vy = 0.0f; }
    ek_texture_t tex = s->textures[i % s->texture_count];
    if (s->depth) ek_draw_depth(e, p->y);
    if (s->text) {
      if (i >= STRESS_LABELS) continue;
      // 100 distinct strings: the lanes' shaping caches hit after the first frame.
      c8 label[16];
      sp_str_r r = sp_fmt_buf(label, sizeof(label), "ek {}", sp_fmt_uint(i % 100u));
      if (!r.err) ek_draw_text_pro(e, r.value, (ek_vec2_t){ p->x, p->y },
                                  &(ek_text_style_t){ .size = 12, .color = EK_COLOR(220, 230, 255, 255) });
      continue;
    }
    if (s->rotate) {
      ek_draw_texture_pro(e, tex, src, (ek_rect_t){ p->x + half, p->y + half, size, size }, (ek_vec2_t){ half, half },
                          s->time * 90.0f + (f32)(i & 255u), EK_WHITE);
    } else {
      ek_draw_texture_rect(e, tex, src, (ek_rect_t){ p->x, p->y, size, size }, EK_WHITE);
    }
  }
}

// A disc with a darker rim and a highlight: the first four in four colours, the rest round the colour wheel.
static ek_texture_t stress_texture(ek_t *e, u32 kind) {
  _Static_assert(STRESS_SIZE == 16u, "the texture loop assumes 16x16");
  const u8 four[4][3] = { { 240, 90, 80 }, { 90, 200, 110 }, { 90, 140, 240 }, { 240, 200, 80 } };
  u8 tint[3];
  if (kind < 4u) {
    for (u32 c = 0; c < 3; c++) tint[c] = four[kind][c];
  } else {
    f32 h = (f32)kind / (f32)STRESS_TEXTURES * 6.2831853f;
    for (u32 c = 0; c < 3; c++) tint[c] = (u8)(150.0f + 90.0f * ek_cosf(h - (f32)c * 2.0943951f));
  }
  u8 texels[STRESS_SIZE * STRESS_SIZE * 4];
  for (u32 y = 0; y < STRESS_SIZE; y++) {
    for (u32 x = 0; x < STRESS_SIZE; x++) {
      f32 dx = (f32)x + 0.5f - 8.0f, dy = (f32)y + 0.5f - 8.0f;
      f32 d = ek_sqrtf(dx * dx + dy * dy);
      f32 alpha = EK_CLAMP((7.5f - d) * 1.5f, 0.0f, 1.0f);
      f32 light = d > 6.0f ? 0.6f : (dx + dy < -5.0f ? 1.25f : 1.0f);
      u8 *t = &texels[(y * STRESS_SIZE + x) * 4u];
      for (u32 c = 0; c < 3; c++) t[c] = (u8)EK_MIN((f32)tint[c] * light, 255.0f);
      t[3] = (u8)(alpha * 255.0f + 0.5f);
    }
  }
  return ek_texture_create(e, STRESS_SIZE, STRESS_SIZE, texels);
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open(e, 1280, 720, "ek 09 stress")) return NULL;
  stress_t *s = EK_PUSH(ek_arena(e), stress_t);
  for (u32 i = 0; i < STRESS_TEXTURES; i++) {
    s->textures[i] = stress_texture(e, i);
    if (!s->textures[i].v) return NULL;
  }
  s->texture_count = 1;
  s->sprites = EK_PUSH_ARRAY(ek_arena(e), stress_sprite_t, STRESS_MAX);
  s->width = (f32)ek_screen_width(e);
  s->height = (f32)ek_screen_height(e);
  s->count = 500000;
  s->panel = true;
  stress_spawn(s, 0, s->count);
  return s;
}

static void stress_log(stress_t *s) {
  EK_LOG(EK_LOG_INFO, "stress", "{} sprites | depth sort {} | textures {} | rotate {} | tiny {} | text {}",
         sp_fmt_uint(s->count), sp_fmt_cstr(s->depth ? "on" : "off"), sp_fmt_uint(s->texture_count),
         sp_fmt_cstr(s->rotate ? "on" : "off"), sp_fmt_cstr(s->tiny ? "on" : "off"), sp_fmt_cstr(s->text ? "on" : "off"));
}

// Doubles or halves the count (1k .. 4M).
static void stress_resize(stress_t *s, bool up) {
  if (up && s->count < STRESS_MAX) {
    stress_spawn(s, s->count, s->count * 2u);
    s->count *= 2u;
  } else if (!up && s->count > 1000u) {
    s->count /= 2u;
  }
}

// The dev panel: the count, the modes, the engine's numbers.
static bool stress_panel(ek_t *e, stress_t *s) {
  bool changed = false;
  ek_ui_t *ui = ek_ui(e);
  EK_UI_WINDOW(ui, "Stress", .pos = { 12, 12 }, .width = 290, .open = &s->panel, .icon = EK_UI_ICON_GEAR) {
    ek_stats_t st = ek_stats(e);
    ek_ui_labelf(ui, "{:.1} fps   {:.2} ms a frame", sp_fmt_float((f64)ek_fps(e)), sp_fmt_float((f64)s->dt * 1000.0));
    ek_ui_labelf(ui, "game {:.2} ms   render {:.2} ms", sp_fmt_float((f64)st.game_ms), sp_fmt_float((f64)st.render_ms));
    ek_ui_labelf(ui, "{} sprites drawn, {} batches, {} lanes", sp_fmt_uint(st.sprites), sp_fmt_uint(st.batches), sp_fmt_uint(st.lanes));
    ek_ui_separator(ui);
    EK_UI_ROW(ui) {
      if (ek_ui_button(ui, sp_str_lit("Half")).clicked && s->count > 1000u) stress_resize(s, false), changed = true;
      if (ek_ui_button(ui, sp_str_lit("Double")).clicked && s->count < STRESS_MAX) stress_resize(s, true), changed = true;
      ek_ui_labelf(ui, "{} {}", sp_fmt_uint(s->text ? EK_MIN(s->count, STRESS_LABELS) : s->count),
                   sp_fmt_cstr(s->text ? "labels" : "sprites"));
    }
    changed = ek_ui_checkbox(ui, sp_str_lit("Sort by depth (Y)"), &s->depth).changed || changed;
    sp_str_t textures = s->texture_count == 1u ? sp_str_lit("One texture (T)")
                      : s->texture_count == 4u ? sp_str_lit("Four textures, interleaved (T)") : sp_str_lit("64 textures, interleaved (T)");
    if (ek_ui_button(ui, textures).clicked) {
      s->texture_count = s->texture_count == 1u ? 4u : s->texture_count == 4u ? STRESS_TEXTURES : 1u;
      changed = true;
    }
    changed = ek_ui_checkbox(ui, sp_str_lit("Rotate (R)"), &s->rotate).changed || changed;
    changed = ek_ui_checkbox(ui, sp_str_lit("Tiny: 2x2 (S)"), &s->tiny).changed || changed;
    changed = ek_ui_checkbox(ui, sp_str_lit("Text labels (X)"), &s->text).changed || changed;
    ek_ui_text_weak(ui, sp_str_lit("Up/Down double and halve; H hides this panel; Esc quits."));
  }
  return changed;
}

void ek_game_frame(ek_t *e, void *state) {
  stress_t *s = state;
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
  s->width = (f32)ek_screen_width(e);
  s->height = (f32)ek_screen_height(e);
  bool changed = ek_frame_index(e) == 0;
  if (ek_key_pressed(e, EK_KEY_UP) && s->count < STRESS_MAX) {
    stress_resize(s, true);
    changed = true;
  }
  if (ek_key_pressed(e, EK_KEY_DOWN) && s->count > 1000u) {
    stress_resize(s, false);
    changed = true;
  }
  if (ek_key_pressed(e, EK_KEY_Y)) { s->depth = !s->depth; changed = true; }
  if (ek_key_pressed(e, EK_KEY_T)) {
    s->texture_count = s->texture_count == 1u ? 4u : s->texture_count == 4u ? STRESS_TEXTURES : 1u;
    changed = true;
  }
  if (ek_key_pressed(e, EK_KEY_R)) { s->rotate = !s->rotate; changed = true; }
  if (ek_key_pressed(e, EK_KEY_S)) { s->tiny = !s->tiny; changed = true; }
  if (ek_key_pressed(e, EK_KEY_X)) { s->text = !s->text; changed = true; }
  if (ek_key_pressed(e, EK_KEY_H)) s->panel = !s->panel;
  s->dt = ek_frame_dt(e);
  s->time += s->dt;

  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(18, 20, 26, 255));
  if (s->panel && stress_panel(e, s)) changed = true; // before the sprites: this frame draws what it set
  if (changed) stress_log(s);
  stress_task_t task = { e, s };
  ek_lane_assist(stress_block, &task, (s->count + STRESS_PER_TASK - 1u) / STRESS_PER_TASK);
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  stress_t *s = state;
  if (!s) return;
  for (u32 i = 0; i < STRESS_TEXTURES; i++) ek_texture_unload(e, s->textures[i]);
}
