// Sample 36: one description of a struct, and what comes with it (base/ek_reflect.h). A garden of flowers, described
// once with EK_REFLECT: the panel that edits it, the save (which newer versions of the struct still read), the text
// to copy, edit and paste back, and undo are all one call each.
//
//   The panel edits everything.   Ctrl+S save   Ctrl+L load   Ctrl+Z undo   Ctrl+C / Ctrl+V the garden as JSON
//
// Built with -hot, the garden survives changes to flower_t itself: add a field, build, and watch.
#include "ek.h"

typedef enum { PETAL_ROUND, PETAL_POINTED, PETAL_RING } petal_t;
EK_REFLECT_ENUM(petal_t, EK_VALUE(PETAL_ROUND), EK_VALUE(PETAL_POINTED), EK_VALUE(PETAL_RING));

typedef struct {
  ek_vec2_t pos;
  petal_t shape;
  u32 petals;
  f32 size;
  f32 spin;
  ek_color_t color;
  ek_color_t heart;
} flower_t;
EK_REFLECT(flower_t,
  EK_FIELD(ek_vec2_t, pos, .min = 0, .max = 1280, .step = 1, .help = "from the top left"),
  EK_FIELD(petal_t, shape),
  EK_FIELD(u32, petals, .min = 3, .max = 24),
  EK_FIELD(f32, size, .min = 10, .max = 160, .step = 1),
  EK_FIELD(f32, spin, .min = -90, .max = 90, .step = 1, .help = "degrees a second"),
  EK_FIELD(ek_color_t, color),
  EK_FIELD(ek_color_t, heart, .label = "Middle"));

#define GARDEN_MOST 12u
typedef struct {
  c8 name[24];
  bool night;
  f32 wind;
  flower_t flowers[GARDEN_MOST];
  u32 flower_count;
} garden_t;
EK_REFLECT(garden_t,
  EK_FIELD(c8, name),
  EK_FIELD(bool, night),
  EK_FIELD(f32, wind, .max = 1, .step = 0.01),
  EK_FIELD(flower_t, flowers, .len = "flower_count"),
  EK_FIELD(u32, flower_count));

#define UNDO_MOST 64u
typedef struct {
  garden_t garden;
  garden_t undo[UNDO_MOST]; // the newest last
  u32 undo_count;
  garden_t before; // the panel's changes: what it was when the mouse went down
  bool changing;
  ek_request_t load;
  c8 status[96];
} state_t;
// For hot reload. What isn't listed one by one goes as it is.
EK_REFLECT(state_t, EK_FIELD(garden_t, garden), EK_FIELD(garden_t, undo, .len = "undo_count"), EK_FIELD(u32, undo_count),
           EK_FIELD(garden_t, before), EK_FIELD(bool, changing), EK_FIELD_RAW(load), EK_FIELD(c8, status));

static garden_t garden_default(void) {
  return (garden_t){
    .name = "Front garden", .wind = 0.4f, .flower_count = 4,
    .flowers = {
      { { 190, 300 }, PETAL_ROUND, 8, 90, 12, EK_COLOR(240, 120, 150, 255), EK_COLOR(250, 210, 90, 255) },
      { { 430, 420 }, PETAL_POINTED, 13, 110, -8, EK_COLOR(250, 200, 80, 255), EK_COLOR(120, 70, 40, 255) },
      { { 640, 240 }, PETAL_RING, 6, 80, 20, EK_COLOR(130, 170, 250, 255), EK_COLOR(250, 250, 240, 255) },
      { { 700, 520 }, PETAL_ROUND, 5, 70, 0, EK_COLOR(190, 140, 240, 255), EK_COLOR(250, 230, 140, 255) },
    } };
}

static void say(state_t *s, const c8 *what) {
  sp_str_r r = sp_fmt_buf(s->status, sizeof s->status - 1u, "{}", sp_fmt_cstr(what));
  s->status[r.err ? 0 : r.value.len] = 0;
  EK_LOG(EK_LOG_INFO, "garden", "{}: {}, {} flowers, the first {} wide", sp_fmt_cstr(s->status), sp_fmt_cstr(s->garden.name),
         sp_fmt_uint(s->garden.flower_count), sp_fmt_float((f64)s->garden.flowers[0].size));
}

static void remember(state_t *s, const garden_t *old) {
  if (s->undo_count == UNDO_MOST) {
    s->undo_count--;
    for (u32 i = 0; i < s->undo_count; i++) s->undo[i] = s->undo[i + 1u];
  }
  s->undo[s->undo_count++] = *old;
}

static void garden_undo(state_t *s) {
  if (!s->undo_count) return;
  s->garden = s->undo[--s->undo_count];
  say(s, "undone");
}

static void garden_save(ek_t *e, state_t *s) {
  ek_request_free(e, ek_save_write_value(e, "garden", EK_TYPE(garden_t), &s->garden, 1));
  say(s, "saved");
}

static void garden_copy(ek_t *e, state_t *s) {
  ek_temp_t t = ek_scratch_begin(NULL);
  ek_clipboard_set(e, ek_reflect_to_json(t.arena, EK_TYPE(garden_t), &s->garden));
  ek_temp_end(t);
  say(s, "copied");
}

static void garden_paste(ek_t *e, state_t *s) {
  ek_temp_t t = ek_scratch_begin(NULL);
  garden_t old = s->garden;
  ek_json_error_t error;
  if (ek_reflect_from_json(EK_TYPE(garden_t), &s->garden, ek_clipboard_get(e, t.arena), &error)) {
    remember(s, &old);
    say(s, "pasted");
  } else {
    c8 text[96] = {0};
    sp_str_r r = sp_fmt_buf(text, sizeof text - 1u, "not a garden (line {}): {}", sp_fmt_uint(error.line), sp_fmt_cstr(error.what));
    say(s, r.err ? "not a garden" : text);
  }
  ek_temp_end(t);
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 36 reflect", .width = 1280, .height = 720, .canvas_scale = EK_CANVAS_FIT })) return NULL;
  state_t *s = EK_PUSH(ek_arena(e), state_t);
  s->garden = garden_default();
  ek_save_set_app(e, "ek", "36_reflect");
  s->load = ek_save_read(e, "garden");
  return s;
}

static void draw_flower(ek_t *e, const flower_t *f, f32 wind, u32 index) {
  f32 t = (f32)ek_time(e);
  ek_vec2_t at = { f->pos.x + ek_sinf(t * 1.7f + (f32)index) * wind * 14.0f, f->pos.y };
  ek_draw_line(e, (ek_vec2_t){ f->pos.x, 720 }, at, 7, EK_COLOR(70, 140, 80, 255));
  for (u32 i = 0; i < f->petals; i++) {
    f32 a = 2.0f * EK_PI * (f32)i / (f32)f->petals + t * f->spin * (2.0f * EK_PI / 360.0f);
    ek_vec2_t out = { ek_cosf(a), ek_sinf(a) }, side = { -out.y, out.x };
    f32 half = EK_MIN(f->size * 2.0f / (f32)f->petals, f->size * 0.4f);
    ek_vec2_t mid = { at.x + out.x * f->size * 0.62f, at.y + out.y * f->size * 0.62f };
    switch (f->shape) {
      case PETAL_POINTED:
        ek_draw_triangle(e, (ek_vec2_t){ at.x + side.x * half, at.y + side.y * half }, (ek_vec2_t){ at.x - side.x * half, at.y - side.y * half },
                         (ek_vec2_t){ at.x + out.x * f->size, at.y + out.y * f->size }, f->color);
        break;
      case PETAL_RING: ek_draw_ring(e, mid, half * 0.6f, half, 0, 360, f->color); break;
      case PETAL_ROUND:
      default: ek_draw_circle(e, mid, half, f->color); break;
    }
  }
  ek_draw_circle(e, at, f->size * 0.28f, f->heart);
}

void ek_game_frame(ek_t *e, void *state) {
  state_t *s = state;
  if (!s) return;
  if (s->load.v && ek_request_status(e, s->load) != EK_REQUEST_PENDING) {
    ek_err_t err = ek_request_take_value(e, s->load, EK_TYPE(garden_t), &s->garden, NULL);
    s->load = (ek_request_t){0};
    say(s, err == EK_OK ? "loaded" : err == EK_ERR_NOT_FOUND ? "a new garden" : "the save is damaged");
  }

  ek_draw_begin(e);
  ek_ui_t *ui = ek_ui(e);
  bool typing = ek_ui_wants_keyboard(ui), ctrl = ek_key_down(e, EK_KEY_LEFT_CTRL) || ek_key_down(e, EK_KEY_RIGHT_CTRL);
  if (!typing && ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);
  if (ctrl && !typing) {
    if (ek_key_pressed(e, EK_KEY_S)) garden_save(e, s);
    if (ek_key_pressed(e, EK_KEY_L) && !s->load.v) s->load = ek_save_read(e, "garden");
    if (ek_key_pressed(e, EK_KEY_Z)) garden_undo(s);
    if (ek_key_pressed(e, EK_KEY_C)) garden_copy(e, s);
    if (ek_key_pressed(e, EK_KEY_V)) garden_paste(e, s);
  }

  ek_clear(e, s->garden.night ? EK_COLOR(16, 20, 38, 255) : EK_COLOR(196, 226, 240, 255));
  for (u32 i = 0; i < s->garden.flower_count; i++) draw_flower(e, &s->garden.flowers[i], s->garden.wind, i);
  ek_draw_text(e, s->garden.name, (ek_vec2_t){ 24, 20 }, 30, s->garden.night ? EK_WHITE : EK_COLOR(40, 60, 70, 255));

  EK_UI_WINDOW(ui, "Garden", .pos = { 860, 16 }, .width = 400, .height = 680, .resizable = true) {
    EK_UI_ROW(ui) {
      if (ek_ui_button_accent(ui, sp_str_lit("Save")).clicked) garden_save(e, s);
      if (ek_ui_button(ui, sp_str_lit("Load")).clicked && !s->load.v) s->load = ek_save_read(e, "garden");
      if (ek_ui_button(ui, sp_str_lit("Undo")).clicked) garden_undo(s);
      if (ek_ui_button(ui, sp_str_lit("Copy")).clicked) garden_copy(e, s);
      if (ek_ui_button(ui, sp_str_lit("Paste")).clicked) garden_paste(e, s);
    }
    ek_ui_text_weak(ui, sp_cstr_as_str(s->status));
    ek_ui_separator(ui);
    garden_t old = s->garden;
    if (ek_ui_inspect(ui, sp_str_lit("garden"), EK_TYPE(garden_t), &s->garden) && !s->changing) {
      s->before = old; // one undo for a whole drag
      s->changing = true;
    }
  }
  for (u32 i = 0; i < s->garden.flower_count; i++) { // one more from the panel is all zero
    flower_t *f = &s->garden.flowers[i];
    if (!f->petals) *f = (flower_t){ { 120.0f + 60.0f * (f32)i, 600 }, PETAL_ROUND, 7, 60, 10, EK_COLOR(240, 150, 90, 255), EK_COLOR(250, 240, 200, 255) };
  }
  if (s->changing && !ek_mouse_down(e, EK_MOUSE_LEFT) && !typing) {
    remember(s, &s->before);
    s->changing = false;
  }
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}

EK_GAME_STATE(state_t);
