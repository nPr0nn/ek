// Sample 03: keyboard tester. Logs every key event with its modifiers and
// repeats, and the text typed each frame with its codepoints. The title lists
// the keys held right now; the screen lights up while any key is down and
// flashes on each press. Shift+Esc quits: plain Esc is a key like any other.
//
// The log comes from the raw events (ek_events); everything else reads the
// input snapshot (ek_key_down, ek_key_presses, ek_text_input), so the two can
// be compared. Its own unity root, like the other platform samples.
#include "ek_engine.c"

typedef struct {
  f32 flash;
} keyboard_t;

static sp_str_t mods_text(c8 *buf, u64 size, u32 mods) {
  sp_str_r r = sp_fmt_buf(buf, size, "{}{}{}{}{}{}", sp_fmt_cstr(mods & EK_MOD_SHIFT ? " shift" : ""),
                          sp_fmt_cstr(mods & EK_MOD_CTRL ? " ctrl" : ""), sp_fmt_cstr(mods & EK_MOD_ALT ? " alt" : ""),
                          sp_fmt_cstr(mods & EK_MOD_SUPER ? " super" : ""),
                          sp_fmt_cstr(mods & EK_MOD_CAPS_LOCK ? " caps" : ""),
                          sp_fmt_cstr(mods & EK_MOD_NUM_LOCK ? " num" : ""));
  return r.err ? (sp_str_t){0} : r.value;
}

static void update_title(ek_t *e) {
  c8 buf[512];
  sp_io_mem_writer_t w;
  sp_io_mem_writer_from_buffer(&w, buf, sizeof(buf));
  sp_fmt_io(&w.base, "ek 03 keyboard | held:");
  bool any = false;
  for (u32 key = 0; key < EK_KEY_COUNT; key++) {
    if (!ek_key_down(e, (ek_key_t)key)) continue;
    sp_fmt_io(&w.base, " {}", sp_fmt_cstr(ek_key_name((ek_key_t)key)));
    any = true;
  }
  if (!any) sp_fmt_io(&w.base, " none");
  ek_platform_window_set_title(e->platform, sp_io_mem_writer_as_str(&w));
}

static void log_events(ek_t *e) {
  ek_events_t events = ek_events(e);
  for (u32 i = 0; i < events.count; i++) {
    const ek_event_t *ev = &events.items[i];
    c8 mods[64];
    switch (ev->type) {
      case EK_EVENT_KEY_DOWN:
        EK_LOG(EK_LOG_INFO, "key", "down {}{}{}", sp_fmt_cstr(ek_key_name(ev->key.key)),
               sp_fmt_cstr(ev->key.repeat ? " (repeat)" : ""), sp_fmt_str(mods_text(mods, sizeof(mods), ev->key.mods)));
        break;
      case EK_EVENT_KEY_UP:
        EK_LOG(EK_LOG_INFO, "key", "up   {}{}", sp_fmt_cstr(ek_key_name(ev->key.key)),
               sp_fmt_str(mods_text(mods, sizeof(mods), ev->key.mods)));
        break;
      case EK_EVENT_FOCUS_GAINED:
        EK_LOG(EK_LOG_INFO, "key", "focus gained");
        break;
      case EK_EVENT_FOCUS_LOST:
        EK_LOG(EK_LOG_INFO, "key", "focus lost (held keys were released above)");
        break;
      default:
        break;
    }
  }
}

// The frame's typed text, then each codepoint in it.
static void log_text(ek_t *e) {
  sp_str_t text = ek_text_input(e);
  if (!text.len) return;
  c8 buf[512];
  sp_io_mem_writer_t w;
  sp_io_mem_writer_from_buffer(&w, buf, sizeof(buf));
  sp_fmt_io(&w.base, "text '{}'", sp_fmt_str(text));
  for (sp_utf8_it_t it = sp_utf8_it(text); sp_utf8_it_valid(&it); sp_utf8_it_next(&it)) {
    sp_fmt_io(&w.base, " U+{:0>4X}", sp_fmt_uint(it.codepoint));
  }
  EK_LOG(EK_LOG_INFO, "key", "{}", sp_fmt_str(sp_io_mem_writer_as_str(&w)));
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open(e, 960, 540, "ek 03 keyboard")) return NULL;
  keyboard_t *k = EK_PUSH(e->arena, keyboard_t);
  update_title(e);
  EK_LOG(EK_LOG_INFO, "keyboard", "press keys; Shift+Esc quits");
  return k;
}

void ek_game_frame(ek_t *e, void *state) {
  keyboard_t *k = state;
  k->flash = EK_MAX(k->flash - ek_frame_dt(e) * 4.0f, 0.0f);

  log_events(e);
  log_text(e);

  bool changed = false;
  bool any_held = false;
  for (u32 key = 0; key < EK_KEY_COUNT; key++) {
    u32 presses = ek_key_presses(e, (ek_key_t)key);
    if (presses) k->flash = 1.0f;
    // A tap that starts and ends inside one frame never shows as held, but it
    // still counts; so do two taps.
    if (presses > 1 || (presses && !ek_key_down(e, (ek_key_t)key))) {
      EK_LOG(EK_LOG_INFO, "key", "{} pressed {} times within one frame", sp_fmt_cstr(ek_key_name((ek_key_t)key)),
             sp_fmt_uint(presses));
    }
    changed |= ek_key_pressed(e, (ek_key_t)key) || ek_key_released(e, (ek_key_t)key);
    any_held |= ek_key_down(e, (ek_key_t)key);
  }
  if (changed) update_title(e);
  if (ek_key_pressed(e, EK_KEY_ESCAPE) && (ek_mods(e) & EK_MOD_SHIFT)) ek_quit(e);

  ek_window_state_t w = ek_platform_window_state(e->platform);
  if (w.minimized) return;
  ek_gpu_cmd_t *cmd = ek_gpu_frame_begin(e->gpu);
  if (!cmd) return;
  if (!ek_gpu_frame_acquire(e->gpu, cmd, ek_screen_width(e), ek_screen_height(e))) {
    ek_gpu_frame_end(e->gpu, cmd); // nothing to draw into this frame
    return;
  }
  f32 held = any_held ? 0.25f : 0.0f;
  ek_gpu_pass_begin(cmd, &(ek_gpu_pass_desc_t){
    .colors[0] = {
      .texture = ek_gpu_swapchain_texture(e->gpu),
      .load = EK_GPU_LOAD_CLEAR,
      .clear = { 0.02f + 0.3f * k->flash, 0.02f + 0.3f * k->flash, 0.04f + held + 0.3f * k->flash, 1.0f },
    },
    .color_count = 1,
  });
  ek_gpu_pass_end(cmd);
  ek_gpu_frame_end(e->gpu, cmd);
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
}
