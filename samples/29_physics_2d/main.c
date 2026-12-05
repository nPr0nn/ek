// Sample 29: 2D physics (ek_phys2d). Box2D's samples, ported one per file in demos/ (demo.c says what a demo is),
// in a window like Box2D's sample app.
//
//   Left drag: grab a body   Right drag: pan   Wheel, Z/X: zoom   Arrows: pan   Home: the demo's view
//   P pause   . step   R restart   [ ] previous / next demo   Tab: hide the panel   Middle click: explosion
//   Other keys go to the demo (its help lists them).
#include "ek.h"
#include "demo.c"
#include "demos/demos.c"

#define DEMO_ARENA_RESERVE (2ull * 1024ull * 1024ull * 1024ull)
#define PANEL_WIDTH 270.0f

typedef struct {
  const c8 *label;
  u32 flag;
} draw_flag_t;

static const draw_flag_t DRAW_FLAGS[] = {
  { "Shapes", EK_PHYS_DRAW_SHAPES },
  { "Joints", EK_PHYS_DRAW_JOINTS },
  { "Contacts", EK_PHYS_DRAW_CONTACTS },
  { "Contact normals", EK_PHYS_DRAW_CONTACT_NORMALS },
  { "Contact forces", EK_PHYS_DRAW_CONTACT_FORCES },
  { "Friction forces", EK_PHYS_DRAW_FRICTION_FORCES },
  { "Bounds", EK_PHYS_DRAW_BOUNDS },
  { "Mass", EK_PHYS_DRAW_MASS },
  { "Graph colors", EK_PHYS_DRAW_GRAPH_COLORS },
  { "Islands", EK_PHYS_DRAW_ISLANDS },
  { "Sleep##draw", EK_PHYS_DRAW_SLEEP },
};
#define DRAW_FLAG_COUNT (sizeof(DRAW_FLAGS) / sizeof(DRAW_FLAGS[0]))

// Box2D's sample categories, in its order
static const c8 *const CATEGORIES[] = {
  "Benchmark", "Bodies", "Character", "Collision", "Continuous", "Determinism", "Events", "Geometry",
  "Issues", "Joints", "Restitution", "Robustness", "Shapes", "Stacking", "World",
};
#define CATEGORY_COUNT ((u32)(sizeof(CATEGORIES) / sizeof(CATEGORIES[0])))

typedef struct {
  ek_t *e;
  demo_ctx_t ctx;
  ek_arena_t *arena;
  u32 demo;
  ek_fixed_clock_t clock;
  u32 profiled_world; // the demo's world_count when its world got the profiling clock
  u32 single_step;
  bool show_panel;

  // Camera: the centre and the half-height of the view in metres (Box2D's zoom)
  ek_vec2_t cam_center;
  f32 cam_zoom;
  bool panning;
  ek_vec2_t pan_mouse, pan_origin;

  bool draw[DRAW_FLAG_COUNT];

  // Step profile: averages over the last second of steps, and the largest since the demo started
  ek_phys_profile_t prof_sum, prof_avg, prof_peak;
  u32 prof_count;

  ek_vec2_t boom_pos;
  f32 boom_timer;
} app_t;

static sp_str_t cstr(const c8 *s) { return sp_str(s, sp_cstr_len(s)); }

static ek_color_t hex_color(u32 rgb, u8 alpha) {
  return EK_COLOR((u8)(rgb >> 16), (u8)(rgb >> 8), (u8)rgb, alpha);
}

static f32 view_width(ek_t *e, const app_t *a) {
  ek_window_t win = ek_window(e);
  return (f32)win.width - (a->show_panel ? PANEL_WIDTH : 0.0f);
}

static ek_phys2d_draw_config_t view_cfg(ek_t *e, const app_t *a) {
  ek_window_t win = ek_window(e);
  f32 scale = 0.5f * (f32)win.height / a->cam_zoom;
  u32 flags = 0u;
  for (u32 i = 0u; i < DRAW_FLAG_COUNT; i++) {
    if (a->draw[i]) flags |= DRAW_FLAGS[i].flag;
  }
  f32 cx = 0.5f * view_width(e, a);
  f32 cy = 0.5f * (f32)win.height;
  return (ek_phys2d_draw_config_t){
    .origin = { cx, cy },
    .world_center = a->cam_center,
    .scale = scale,
    .flags = flags,
  };
}

static void app_build(app_t *a, u32 index, bool keep_state) {
  a->demo = index;
  bool restart = keep_state;
  demo_build(&a->ctx, DEMOS[index], a->arena, keep_state);
  if (!restart) {
    a->cam_center = a->ctx.camera_center;
    a->cam_zoom = a->ctx.camera_zoom;
  }
  a->clock = (ek_fixed_clock_t){ 0 };
  a->prof_sum = a->prof_avg = a->prof_peak = (ek_phys_profile_t){ 0 };
  a->prof_count = 0u;
  a->boom_timer = 0.0f;
  ek_phys2d_enable_profiling(a->e, a->ctx.world, true);
  a->profiled_world = a->ctx.world_count;
}

static void profile_add(app_t *a) {
  ek_phys_profile_t p = ek_phys2d_world_profile(a->ctx.world);
  f32 *sum = &a->prof_sum.step_ms, *peak = &a->prof_peak.step_ms;
  const f32 *cur = &p.step_ms;
  u32 n = (u32)(sizeof(ek_phys_profile_t) / sizeof(f32));
  for (u32 i = 0u; i < n; i++) {
    sum[i] += cur[i];
    if (cur[i] > peak[i]) peak[i] = cur[i];
  }
  if (++a->prof_count >= (u32)a->ctx.hertz) {
    f32 *avg = &a->prof_avg.step_ms;
    for (u32 i = 0u; i < n; i++) avg[i] = sum[i] / (f32)a->prof_count;
    a->prof_sum = (ek_phys_profile_t){ 0 };
    a->prof_count = 0u;
  }
}

// Keys the demo hears: letters, digits, space and comma, by GLFW's numbers (their ASCII).
static s32 demo_key_of(ek_key_t k) {
  if (k >= EK_KEY_A && k <= EK_KEY_Z) return 'A' + (s32)(k - EK_KEY_A);
  if (k >= EK_KEY_0 && k <= EK_KEY_9) return '0' + (s32)(k - EK_KEY_0);
  if (k == EK_KEY_SPACE) return DEMO_KEY_SPACE;
  if (k == EK_KEY_COMMA) return ',';
  if (k == EK_KEY_LEFT) return DEMO_KEY_LEFT;
  if (k == EK_KEY_RIGHT) return DEMO_KEY_RIGHT;
  if (k == EK_KEY_UP) return DEMO_KEY_UP;
  if (k == EK_KEY_DOWN) return DEMO_KEY_DOWN;
  if (k == EK_KEY_LEFT_SHIFT) return DEMO_KEY_LEFT_SHIFT;
  if (k == EK_KEY_RIGHT_SHIFT) return DEMO_KEY_RIGHT_SHIFT;
  if (k == EK_KEY_LEFT_CTRL) return DEMO_KEY_LEFT_CONTROL;
  if (k == EK_KEY_RIGHT_CTRL) return DEMO_KEY_RIGHT_CONTROL;
  return 0;
}

static void app_keys(ek_t *e, app_t *a) {
  demo_ctx_t *c = &a->ctx;
  if (ek_key_pressed(e, EK_KEY_R)) app_build(a, a->demo, false);
  if (ek_key_pressed(e, EK_KEY_P)) c->pause = !c->pause;
  if (ek_key_pressed(e, EK_KEY_PERIOD)) a->single_step += 1u;
  if (ek_key_pressed(e, EK_KEY_LEFT_BRACKET)) app_build(a, a->demo == 0u ? DEMO_COUNT - 1u : a->demo - 1u, false);
  if (ek_key_pressed(e, EK_KEY_RIGHT_BRACKET)) app_build(a, a->demo + 1u >= DEMO_COUNT ? 0u : a->demo + 1u, false);
  if (ek_key_pressed(e, EK_KEY_TAB)) a->show_panel = !a->show_panel;
  if (ek_key_pressed(e, EK_KEY_HOME)) { a->cam_center = c->camera_center; a->cam_zoom = c->camera_zoom; }

  // Held camera keys (Box2D's: arrows pan, Z and X zoom)
  f32 dt = EK_MIN(ek_frame_dt(e), 0.05f);
  f32 pan = 2.0f * a->cam_zoom * dt;
  if (ek_key_down(e, EK_KEY_LEFT)) a->cam_center.x -= pan;
  if (ek_key_down(e, EK_KEY_RIGHT)) a->cam_center.x += pan;
  if (ek_key_down(e, EK_KEY_DOWN)) a->cam_center.y -= pan;
  if (ek_key_down(e, EK_KEY_UP)) a->cam_center.y += pan;
  if (ek_key_down(e, EK_KEY_Z)) a->cam_zoom = EK_MIN(a->cam_zoom * (1.0f + 2.0f * dt), 1000.0f);
  if (ek_key_down(e, EK_KEY_X)) a->cam_zoom = EK_MAX(a->cam_zoom / (1.0f + 2.0f * dt), 0.05f);

  for (u32 k = 0u; k < EK_KEY_COUNT; k++) {
    s32 dk = demo_key_of((ek_key_t)k);
    if (dk == 0 || dk == 'R' || dk == 'P' || dk == 'Z' || dk == 'X') continue;
    if (ek_key_pressed(e, (ek_key_t)k)) {
      demo_set_key(c, dk, true);
      demo_key(c, dk);
    } else if (!ek_key_down(e, (ek_key_t)k)) {
      demo_set_key(c, dk, false);
    }
  }
}

static void app_mouse(ek_t *e, app_t *a, ek_phys2d_draw_config_t *cfg, bool ui_has_mouse) {
  demo_ctx_t *c = &a->ctx;
  ek_vec2_t mpos = ek_mouse_pos(e);
  if (!ui_has_mouse) {
    f32 wheel = ek_mouse_wheel(e).y;
    if (wheel != 0.0f) a->cam_zoom = ek_clampf(a->cam_zoom * (wheel > 0.0f ? 1.0f / 1.1f : 1.1f), 0.05f, 1000.0f);
    if (ek_mouse_pressed(e, EK_MOUSE_RIGHT)) {
      a->panning = true;
      a->pan_mouse = mpos;
      a->pan_origin = a->cam_center;
    }
  }
  if (ek_mouse_released(e, EK_MOUSE_RIGHT)) a->panning = false;
  if (a->panning) {
    a->cam_center.x = a->pan_origin.x - (mpos.x - a->pan_mouse.x) / cfg->scale;
    a->cam_center.y = a->pan_origin.y + (mpos.y - a->pan_mouse.y) / cfg->scale;
  }
  *cfg = view_cfg(e, a);
  ek_vec2_t p = ek_phys2d_screen_to_world(mpos, cfg);

  s32 mods = 0;
  if (ek_key_down(e, EK_KEY_LEFT_SHIFT) || ek_key_down(e, EK_KEY_RIGHT_SHIFT)) mods |= DEMO_MOD_SHIFT;
  if (ek_key_down(e, EK_KEY_LEFT_CTRL) || ek_key_down(e, EK_KEY_RIGHT_CTRL)) mods |= DEMO_MOD_CONTROL;
  if (!ui_has_mouse && ek_mouse_pressed(e, EK_MOUSE_LEFT)) demo_mouse_down(c, p, DEMO_MOUSE_LEFT, mods);
  if (!ui_has_mouse && ek_mouse_pressed(e, EK_MOUSE_MIDDLE)) {
    ek_phys2d_explosion_t ex = { .position = p, .radius = 0.4f * a->cam_zoom, .falloff = 0.1f * a->cam_zoom, .impulse_per_length = 10.0f };
    ek_phys2d_world_explode(c->world, &ex);
    a->boom_pos = p;
    a->boom_timer = 0.45f;
  }
  demo_mouse_move(c, p);
  if (ek_mouse_released(e, EK_MOUSE_LEFT)) demo_mouse_up(c, p, DEMO_MOUSE_LEFT);
}

static void app_step(ek_t *e, app_t *a) {
  demo_ctx_t *c = &a->ctx;
  u32 steps = 0u;
  if (!c->pause) {
    steps = EK_MIN(ek_fixed_steps(e, &a->clock, c->hertz), 2u);
  } else if (a->single_step > 0u) {
    steps = 1u;
    a->single_step -= 1u;
  }
  ek_vec2_t view = c->camera_center;
  if (steps == 0u && c->pause) demo_frame(c, 0.0f); // Box2D steps a paused world with a zero time step
  for (u32 i = 0u; i < steps; i++) {
    demo_frame(c, 1.0f / c->hertz);
    profile_add(a);
    if (c->restart) {
      app_build(a, a->demo, true);
      return;
    }
  }
  // A demo that made its world again (Benchmark / Cast) gets the clock again
  if (c->world_count != a->profiled_world) {
    ek_phys2d_enable_profiling(e, c->world, true);
    a->profiled_world = c->world_count;
  }
  // A demo that moves its camera (following a car or a character) moves the view
  if (view.x != c->camera_center.x || view.y != c->camera_center.y) a->cam_center = c->camera_center;
}

// The demo's own drawing
static void app_draw_demo(ek_t *e, const app_t *a, const ek_phys2d_draw_config_t *cfg) {
  const demo_ctx_t *c = &a->ctx;
  f32 text_y = 12.0f;
  for (u32 i = 0u; i < c->draw_count; i++) {
    const demo_draw_cmd_t *d = &c->draw[i];
    ek_color_t col = hex_color(d->color, 255);
    ek_vec2_t p[8];
    for (u32 k = 0u; k < d->count && k < 8u; k++) p[k] = ek_phys2d_world_to_screen(d->p[k], cfg);
    f32 r = d->radius * cfg->scale;
    switch ((demo_draw_kind_t)d->kind) {
    case DEMO_DRAW_SEGMENT: ek_draw_line(e, p[0], p[1], 1.5f, col); break;
    case DEMO_DRAW_POINT: ek_draw_circle(e, p[0], 0.5f * d->radius, col); break;
    case DEMO_DRAW_CIRCLE: ek_draw_circle_pro(e, p[0], r, &(ek_shape_style_t){ .color = col, .outline = 1.5f }); break;
    case DEMO_DRAW_SOLID_CIRCLE:
      ek_draw_circle(e, p[0], r, hex_color(d->color, 90));
      ek_draw_line(e, p[0], p[1], 1.5f, col);
      break;
    case DEMO_DRAW_POLYGON:
      ek_draw_lines_pro(e, p, d->count, 1.5f, true, &(ek_shape_style_t){ .color = col });
      break;
    case DEMO_DRAW_SOLID_POLYGON:
      ek_draw_polygon(e, p, d->count, hex_color(d->color, 90));
      ek_draw_lines_pro(e, p, d->count, 1.5f, true, &(ek_shape_style_t){ .color = col });
      break;
    case DEMO_DRAW_CAPSULE:
      ek_draw_line_pro(e, p[0], p[1], 2.0f * r, &(ek_shape_style_t){ .color = hex_color(d->color, 90), .cap = EK_CAP_ROUND });
      break;
    case DEMO_DRAW_TRANSFORM:
      ek_draw_line(e, p[0], p[1], 1.5f, EK_COLOR(230, 60, 60, 255));
      ek_draw_line(e, p[0], p[2], 1.5f, EK_COLOR(60, 230, 60, 255));
      break;
    case DEMO_DRAW_STRING:
      ek_draw_text_pro(e, sp_str(c->text + d->text_offset, d->text_len), p[0], &(ek_text_style_t){ .size = 14.0f, .color = col });
      break;
    case DEMO_DRAW_TEXT_LINE:
      ek_draw_text_pro(e, sp_str(c->text + d->text_offset, d->text_len), (ek_vec2_t){ 12.0f, text_y },
                       &(ek_text_style_t){ .size = 15.0f, .color = col });
      text_y += 19.0f;
      break;
    }
  }
}

static void app_param_ui(ek_ui_t *ui, app_t *a) {
  demo_ctx_t *c = &a->ctx;
  const demo_def_t *def = c->def;
  for (u32 i = 0u; i < def->param_count; i++) {
    if (def->visible && !def->visible(&a->ctx, i)) continue;
    const demo_param_t *p = &def->params[i];
    u8 *field = (u8 *)c->state + p->offset;
    bool changed = false;
    switch (p->kind) {
    case DEMO_PARAM_F32: changed = ek_ui_slider(ui, cstr(p->label), (f32 *)field, p->min, p->max).changed; break;
    case DEMO_PARAM_S32: changed = ek_ui_drag_s32(ui, cstr(p->label), (s32 *)field, 0.1f, (s32)p->min, (s32)p->max).changed; break;
    case DEMO_PARAM_BOOL: changed = ek_ui_checkbox(ui, cstr(p->label), (bool *)field).changed; break;
    case DEMO_PARAM_CHOICE: {
      u32 v = (u32)*(s32 *)field;
      changed = ek_ui_dropdown(ui, cstr(p->label), p->choices, p->choice_count, &v).changed;
      *(s32 *)field = (s32)v;
    } break;
    case DEMO_PARAM_BUTTON: changed = ek_ui_button(ui, cstr(p->label)).clicked; break;
    }
    if (changed && def->changed) def->changed(c, i);
  }
}

static void app_panel(ek_t *e, ek_ui_t *ui, app_t *a) {
  demo_ctx_t *c = &a->ctx;
  ek_phys_counters_t cnt = ek_phys2d_world_counters(c->world);
  EK_UI_BOX(ui, "panel", .direction = EK_UI_COLUMN, .width = EK_UI_FIXED(PANEL_WIDTH), .height = EK_UI_PERCENT(1),
            .padding = EK_UI_PAD(12), .gap = 8, .background = EK_COLOR(22, 26, 36, 235), .border = EK_COLOR(52, 60, 80, 255),
            .border_width = 1.0f, .floating = { .kind = EK_UI_FLOAT_SCREEN, .self = EK_UI_RIGHT_TOP, .to = EK_UI_RIGHT_TOP }) {
    ek_ui_scroll_begin(ui, sp_str_lit("panel_scroll"), &(ek_ui_box_desc_t){
      .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN, .gap = 8, .scroll_y = true });

    // Category, then the demo
    u32 category = 0u;
    for (u32 i = 0u; i < CATEGORY_COUNT; i++) {
      if (sp_cstr_equal(CATEGORIES[i], c->def->category)) category = i;
    }
    u32 picked_category = category;
    if (ek_ui_dropdown(ui, sp_str_lit("Category"), CATEGORIES, CATEGORY_COUNT, &picked_category).changed) {
      for (u32 i = 0u; i < DEMO_COUNT; i++) {
        if (sp_cstr_equal(DEMOS[i]->category, CATEGORIES[picked_category])) {
          app_build(a, i, false);
          break;
        }
      }
    }
    const c8 *names[64];
    u32 indices[64];
    u32 n = 0u, picked = 0u;
    for (u32 i = 0u; i < DEMO_COUNT && n < 64u; i++) {
      if (!sp_cstr_equal(DEMOS[i]->category, c->def->category)) continue;
      if (i == a->demo) picked = n;
      names[n] = DEMOS[i]->name;
      indices[n++] = i;
    }
    if (ek_ui_dropdown(ui, sp_str_lit("Demo"), names, n, &picked).changed) app_build(a, indices[picked], false);
    if (c->def->help) ek_ui_text_weak(ui, cstr(c->def->help));

    EK_UI_BOX(ui, "ctrl", .direction = EK_UI_ROW, .gap = 6, .align_y = EK_UI_ALIGN_CENTER) {
      if (ek_ui_button(ui, c->pause ? sp_str_lit("Play") : sp_str_lit("Pause")).clicked) c->pause = !c->pause;
      if (ek_ui_button(ui, sp_str_lit("Step")).clicked) { c->pause = true; a->single_step += 1u; }
      if (ek_ui_button(ui, sp_str_lit("Restart")).clicked) app_build(a, a->demo, false);
    }

    if (c->def->param_count > 0u && ek_ui_collapsing(ui, sp_str_lit("Controls"), true)) app_param_ui(ui, a);

    if (ek_ui_collapsing(ui, sp_str_lit("World"), false)) {
      ek_ui_drag_f32(ui, sp_str_lit("Hertz"), &c->hertz, 0.5f, 5.0f, 240.0f);
      ek_ui_drag_s32(ui, sp_str_lit("Sub-steps"), &c->sub_steps, 0.05f, 1, 50);
      ek_ui_drag_s32(ui, sp_str_lit("Restitution iterations"), &c->restitution_iterations, 0.05f, 0, 10);
      ek_ui_checkbox(ui, sp_str_lit("Sleep"), &c->enable_sleep);
      ek_ui_checkbox(ui, sp_str_lit("Warm starting"), &c->enable_warm_starting);
      ek_ui_checkbox(ui, sp_str_lit("Continuous"), &c->enable_continuous);
      ek_ui_checkbox(ui, sp_str_lit("Dynamic continuous"), &c->enable_dynamic_continuous);
      ek_ui_checkbox(ui, sp_str_lit("Restitution propagation"), &c->enable_restitution_propagation);
    }
    if (ek_ui_collapsing(ui, sp_str_lit("Debug draw"), false)) {
      for (u32 i = 0u; i < DRAW_FLAG_COUNT; i++) ek_ui_checkbox(ui, cstr(DRAW_FLAGS[i].label), &a->draw[i]);
    }
    if (ek_ui_collapsing(ui, sp_str_lit("Stats"), true)) {
      ek_ui_labelf(ui, "Bodies {} (awake {})", sp_fmt_uint(cnt.body_count), sp_fmt_uint(cnt.awake_body_count));
      ek_ui_labelf(ui, "Shapes {}  Joints {}", sp_fmt_uint(cnt.shape_count), sp_fmt_uint(cnt.joint_count));
      ek_ui_labelf(ui, "Contacts {}  Islands {}", sp_fmt_uint(cnt.contact_count), sp_fmt_uint(cnt.island_count));
      ek_ui_labelf(ui, "Steps {}  FPS {}", sp_fmt_uint(c->step_count), sp_fmt_uint((u32)(ek_fps(e) + 0.5f)));
    }
    if (ek_ui_collapsing(ui, sp_str_lit("Profile (ms: avg, max)"), false)) {
      static const c8 *const prof_names[] = { "step", "pairs", "collide", "solve", "constraints", "transforms", "bullets", "sensors" };
      const f32 *avg = &a->prof_avg.step_ms, *peak = &a->prof_peak.step_ms;
      for (u32 i = 0u; i < sizeof(prof_names) / sizeof(prof_names[0]); i++) {
        ek_ui_labelf(ui, "{} {} {}", sp_fmt_cstr(prof_names[i]), sp_fmt_float(avg[i]), sp_fmt_float(peak[i]));
      }
    }
    ek_ui_scroll_end(ui);
  }
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open_pro(e, &(ek_window_config_t){ .title = "ek 29 physics 2d", .width = 1280, .height = 720, .resizable = true })) {
    return NULL;
  }
  app_t *a = EK_PUSH(ek_arena(e), app_t);
  a->e = e;
  a->arena = ek_arena_create(DEMO_ARENA_RESERVE);
  a->show_panel = true;
  a->draw[0] = a->draw[1] = true; // shapes, joints
  demo_settings_default(&a->ctx);
  app_build(a, 0u, false);
  return a;
}

void ek_game_frame(ek_t *e, void *state) {
  app_t *a = (app_t *)state;
  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(0x13, 0x16, 0x1e, 255));
  ek_ui_t *ui = ek_ui(e);

  if (!ek_ui_wants_keyboard(ui)) app_keys(e, a);
  ek_phys2d_draw_config_t cfg = view_cfg(e, a);
  app_mouse(e, a, &cfg, ek_ui_wants_mouse(ui));
  app_step(e, a);
  if (a->boom_timer > 0.0f) a->boom_timer = EK_MAX(0.0f, a->boom_timer - EK_MIN(ek_frame_dt(e), 0.05f));

  ek_phys2d_debug_draw_ek(e, a->ctx.world, &cfg);
  app_draw_demo(e, a, &cfg);

  // The drag: a line from the grabbed point to the mouse
  demo_ctx_t *c = &a->ctx;
  if (ek_phys2d_joint_valid(c->world, c->mouse_joint)) {
    ek_vec2_t anchor = ek_phys2d_body_world_point(c->world, ek_phys2d_joint_get_body_b(c->world, c->mouse_joint),
                                              ek_phys2d_joint_get_local_frame_b(c->world, c->mouse_joint).p);
    ek_draw_line(e, ek_phys2d_world_to_screen(anchor, &cfg), ek_phys2d_world_to_screen(c->mouse_point, &cfg), 1.5f, EK_COLOR(120, 230, 120, 220));
  }
  if (a->boom_timer > 0.0f) {
    f32 k = 1.0f - a->boom_timer / 0.45f;
    ek_draw_circle_pro(e, ek_phys2d_world_to_screen(a->boom_pos, &cfg), (0.05f + k * 0.35f) * a->cam_zoom * cfg.scale,
                       &(ek_shape_style_t){ .color = EK_COLOR(255, 170, 60, (u8)((1.0f - k) * 220.0f)), .outline = 3.0f });
  }

  if (a->show_panel) app_panel(e, ui, a);
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  app_t *a = (app_t *)state;
  if (!a) return;
  demo_shutdown(&a->ctx);
  if (a->arena) ek_arena_destroy(a->arena);
}
