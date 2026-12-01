// The UI core's benchmark: scenes built and laid out for many frames, without
// a window (text is measured by a monospace stand-in). One line per scene:
// boxes, then the mean of begin, build and layout in microseconds a frame, and
// a hash of everything the layout said. The same hash before and after a
// change to the layout: the same picture.
//
//   ./build tools && out/tools/ui_bench [frames] [scene]
#define EK_BASE_ONLY
#include "ek_engine.c"

static ek_vec2_t bench_measure(void *user, sp_str_t text, ek_font_t font, f32 size, f32 wrap) {
  (void)user;
  (void)font;
  f32 w = size * 0.55f, widest = 0.0f, line = 0.0f;
  u32 lines = 1;
  for (u32 i = 0; i < text.len;) {
    u32 j = i;
    while (j < text.len && text.data[j] != ' ') j++;
    f32 word = w * (f32)(j - i);
    if (line > 0.0f && wrap > 0.0f && line + w + word > wrap) {
      widest = EK_MAX(widest, line);
      line = word;
      lines++;
    } else {
      line += (line > 0.0f ? w : 0.0f) + word;
    }
    i = j + 1u;
  }
  return (ek_vec2_t){ EK_MAX(widest, line), size * 1.3f * (f32)lines };
}

static sp_str_t bench_label(ek_arena_t *arena, const char *prefix, u32 n) {
  c8 *p = ek_arena_push(arena, 24, 1);
  u32 len = 0, div = 1;
  while (prefix[len]) p[len] = prefix[len], len++;
  while (n / div >= 10u) div *= 10u;
  for (; div; div /= 10u) p[len++] = (c8)('0' + n / div % 10u);
  return (sp_str_t){ p, len };
}

typedef void bench_scene_fn(ek_ui_t *ui, ek_arena_t *labels, u32 frame);

// The numbers' scene: 5000 buttons in rows of 50.
static void scene_buttons(ek_ui_t *ui, ek_arena_t *labels, u32 frame) {
  (void)frame;
  EK_UI_BOX(ui, "all", .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN) {
    for (u32 row = 0; row < 100; row++) EK_UI_ROW(ui, .flags = 0) {
      for (u32 i = 0; i < 50; i++) ek_ui_button(ui, bench_label(labels, "B", row * 50u + i));
    }
  }
}

// Panels of forms side by side: what a tool's screen is made of.
static void scene_tool(ek_ui_t *ui, ek_arena_t *labels, u32 frame) {
  EK_UI_BOX(ui, "all", .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_ROW, .gap = 6, .padding = EK_UI_PAD(6)) {
    for (u32 panel = 0; panel < 6; panel++) {
      ek_ui_box_begin(ui, bench_label(labels, "panel", panel), &(ek_ui_box_desc_t){ .width = EK_UI_GROW(.min = 90), .height = EK_UI_GROW(),
        .direction = EK_UI_COLUMN, .gap = 4, .padding = EK_UI_PAD(8), .background = EK_COLOR(30, 30, 34, 255), .scroll_y = true });
      for (u32 i = 0; i < 24; i++) {
        bool on = ((i + frame / 30u) & 1u) != 0;
        f32 v = (f32)i / 24.0f;
        EK_UI_ROW(ui, .width = EK_UI_GROW()) {
          ek_ui_text_box(ui, (sp_str_t){0}, bench_label(labels, "Property ", i), NULL,
                         &(ek_ui_box_desc_t){ .width = EK_UI_PERCENT(0.4f), .flags = EK_UI_ELLIPSIS });
          if (i % 3u == 0) ek_ui_checkbox(ui, bench_label(labels, "on##", i), &on);
          else if (i % 3u == 1) ek_ui_slider(ui, bench_label(labels, "##s", i), &v, 0.0f, 1.0f);
          else ek_ui_button(ui, bench_label(labels, "Edit##", i));
        }
      }
      ek_ui_box_end(ui);
    }
  }
}

// A long scrolling list: 2000 rows of cells, nearly all out of view.
static void scene_list(ek_ui_t *ui, ek_arena_t *labels, u32 frame) {
  (void)frame;
  EK_UI_BOX(ui, "list", .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN, .scroll_y = true) {
    for (u32 i = 0; i < 2000; i++) {
      ek_ui_box_begin(ui, bench_label(labels, "row", i), &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .gap = 6, .padding = EK_UI_PAD_XY(6, 2),
        .align_y = EK_UI_ALIGN_CENTER, .flags = EK_UI_CLICKABLE, .background = (i & 1u) ? EK_COLOR(30, 30, 30, 255) : EK_COLOR(34, 34, 34, 255) });
      ek_ui_text_box(ui, (sp_str_t){0}, bench_label(labels, "name of item ", i), NULL, &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .flags = EK_UI_ELLIPSIS });
      ek_ui_text_box(ui, (sp_str_t){0}, bench_label(labels, "", i * 37u), NULL, &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(80) });
      ek_ui_text_box(ui, (sp_str_t){0}, sp_str_lit("kind"), NULL, NULL);
      ek_ui_box_end(ui);
    }
  }
}

// Text that wraps, boxes that shrink and grow against each other, percents, caps, floating badges.
static void scene_flow(ek_ui_t *ui, ek_arena_t *labels, u32 frame) {
  EK_UI_BOX(ui, "flow", .width = EK_UI_GROW(), .height = EK_UI_GROW(), .direction = EK_UI_COLUMN, .gap = 3, .scroll_y = true) {
    for (u32 i = 0; i < 300; i++) {
      ek_ui_box_begin(ui, bench_label(labels, "r", i), &(ek_ui_box_desc_t){ .width = EK_UI_GROW(), .gap = 5, .padding = EK_UI_PAD(3) });
      for (u32 k = 0; k < 4; k++) {
        ek_ui_box_desc_t d = { .padding = EK_UI_PAD(2) };
        if (k == 0) d.width = EK_UI_GROW(.min = 40, .max = 60.0f + (f32)(i % 7u) * 40.0f);
        if (k == 1) d.width = EK_UI_PERCENT(0.1f + 0.05f * (f32)(i % 5u));
        if (k == 2) d.width = EK_UI_GROW();
        d.flags = k == 3 ? EK_UI_ANIMATE_X : 0u;
        ek_ui_text_box(ui, (sp_str_t){0}, sp_str_lit("several words that wrap when there isn't room for all of them in one line"), NULL, &d);
      }
      ek_ui_box_begin(ui, (sp_str_t){0}, &(ek_ui_box_desc_t){ .width = EK_UI_FIXED(9), .height = EK_UI_PERCENT(0.5f), .background = EK_COLOR(200, 60, 60, 255),
        .floating = { .kind = EK_UI_FLOAT_PARENT, .self = EK_UI_RIGHT_TOP, .to = EK_UI_RIGHT_TOP, .offset = { -2, 2 }, .z = (s32)((i + frame) % 3u) } });
      ek_ui_box_end(ui);
      ek_ui_box_end(ui);
    }
  }
}

static u64 bench_mix(u64 h, const void *p, u64 n) {
  const u8 *b = p;
  for (u64 i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
  return h;
}

int main(int argc, char **argv) {
  struct { const char *name; bench_scene_fn *fn; } scenes[] = {
    { "buttons", scene_buttons }, { "tool", scene_tool }, { "list", scene_list }, { "flow", scene_flow } };
  u32 frames = 500;
  if (argc > 1) sp_parse_u32_ex(sp_cstr_as_str(argv[1]), &frames);
  for (u32 s = 0; s < EK_ARRAY_COUNT(scenes); s++) {
    if (argc > 2 && !sp_cstr_equal(argv[2], scenes[s].name)) continue;
    ek_arena_t *arena = ek_arena_create(EK_MB(512)), *labels = ek_arena_create(EK_MB(64));
    ek_lane_group_t *one = ek_lane_group_create(arena, 1);
    ek_lane_enter(ek_lane_group_ctx(one, 0));
    ek_ui_t *ui = ek_ui_create(arena, &(ek_ui_host_t){ .measure = bench_measure });
    u64 ns[3] = {0}, hash = 14695981039346656037ull;
    u32 boxes = 0;
    for (u32 f = 0; f < frames; f++) {
      ek_arena_clear(labels);
      // A mouse that wanders, clicks and scrolls: hover, presses, easing.
      ek_ui_input_t in = { .mouse = { (f32)((f * 13u) % 1600u), (f32)((f * 7u) % 900u) }, .dt = 1.0f / 60.0f, .size = { 1600, 900 }, .scale = 1.0f };
      in.mouse_pressed[0] = f % 40u == 10u;
      in.mouse_down[0] = f % 40u >= 10u && f % 40u < 14u;
      in.mouse_released[0] = f % 40u == 14u;
      in.wheel.y = f % 20u == 0 ? -1.0f : 0.0f;
      u64 t0 = ek_platform_time_ns();
      ek_ui_frame_begin(ui, &in);
      u64 t1 = ek_platform_time_ns();
      scenes[s].fn(ui, labels, f);
      u64 t2 = ek_platform_time_ns();
      ek_ui_frame_end(ui);
      u64 t3 = ek_platform_time_ns();
      if (f >= frames / 5u) { // past the first frames
        ns[0] += t1 - t0;
        ns[1] += t2 - t1;
        ns[2] += t3 - t2;
      }
      if (f < 60u || f % 16u == 0) {
        const ek_ui_draw_item_t *items;
        boxes = ek_ui_draw_items(ui, &items);
        hash = bench_mix(hash, &boxes, sizeof(boxes));
        for (u32 i = 0; i < boxes; i++) {
          const ek_ui_draw_item_t *it = &items[i];
          hash = bench_mix(hash, &it->rect, sizeof(it->rect));
          hash = bench_mix(hash, &it->clip, sizeof(it->clip));
          hash = bench_mix(hash, &it->wrap, sizeof(it->wrap));
          hash = bench_mix(hash, &it->hot, sizeof(it->hot));
          hash = bench_mix(hash, &it->active, sizeof(it->active));
          hash = bench_mix(hash, &it->alpha, sizeof(it->alpha));
          hash = bench_mix(hash, &it->kind, sizeof(it->kind));
          hash = bench_mix(hash, it->text.data, it->text.len);
          ek_ui_box_state_t st = ek_ui_box_state(it->box);
          hash = bench_mix(hash, &st.scroll, sizeof(st.scroll));
          hash = bench_mix(hash, &st.content, sizeof(st.content));
        }
      }
    }
    f64 k = 1e-3 / (f64)(frames - frames / 5u);
    sp_log("{}: {} boxes, begin {} us, build {} us, layout {} us, hash {}", sp_fmt_cstr(scenes[s].name), sp_fmt_uint(boxes),
           sp_fmt_uint((u64)((f64)ns[0] * k)), sp_fmt_uint((u64)((f64)ns[1] * k)), sp_fmt_uint((u64)((f64)ns[2] * k)), sp_fmt_uint(hash));
  }
  return 0;
}
