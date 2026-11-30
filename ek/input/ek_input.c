// The input snapshot (ek_input.h).

#define EK_MODS_HELD (EK_MOD_SHIFT | EK_MOD_CTRL | EK_MOD_ALT | EK_MOD_SUPER)
#define EK_MODS_LOCK (EK_MOD_CAPS_LOCK | EK_MOD_NUM_LOCK)

u32 ek_button_presses(ek_button_t b) {
  // Transitions alternate, and the last one leaves the button where it ended:
  // ending down means the odd one out was a press.
  return b.down ? ((u32)b.transitions + 1u) / 2u : (u32)b.transitions / 2u;
}

u32 ek_button_releases(ek_button_t b) {
  return b.down ? (u32)b.transitions / 2u : ((u32)b.transitions + 1u) / 2u;
}

static void ek_input_set(ek_button_t *b, bool down) {
  if (b->down == down) return;
  b->down = down;
  if (b->transitions < 255u) b->transitions++;
}

static bool ek_input_key_held(const ek_input_t *in, ek_key_t left, ek_key_t right) {
  return in->keys[left].down || in->keys[right].down;
}

// Shift, Ctrl, Alt and Super from the keys held now; the locks from the last
// event (which reports the state before it) plus our own toggle on a press.
static void ek_input_update_mods(ek_input_t *in) {
  u32 mods = in->mods & EK_MODS_LOCK;
  if (ek_input_key_held(in, EK_KEY_LEFT_SHIFT, EK_KEY_RIGHT_SHIFT)) mods |= EK_MOD_SHIFT;
  if (ek_input_key_held(in, EK_KEY_LEFT_CTRL, EK_KEY_RIGHT_CTRL)) mods |= EK_MOD_CTRL;
  if (ek_input_key_held(in, EK_KEY_LEFT_ALT, EK_KEY_RIGHT_ALT)) mods |= EK_MOD_ALT;
  if (ek_input_key_held(in, EK_KEY_LEFT_SUPER, EK_KEY_RIGHT_SUPER)) mods |= EK_MOD_SUPER;
  in->mods = mods;
}

static void ek_input_text(ek_input_t *in, u32 codepoint) {
  c8 utf8[4];
  u8 len = sp_utf8_encode(codepoint, utf8);
  if (in->text_len + len > EK_INPUT_TEXT_CAPACITY) {
    in->text_dropped += len;
    return;
  }
  EK_MEM_COPY(in->text + in->text_len, utf8, len);
  in->text_len += len;
}

void ek_input_begin_frame(ek_input_t *in) {
  for (u32 i = 0; i < EK_KEY_COUNT; i++) {
    in->keys[i].transitions = 0;
    in->keys[i].repeats = 0;
  }
  for (u32 i = 0; i < EK_MOUSE_BUTTON_COUNT; i++) in->mouse[i].transitions = 0;
  for (u32 p = 0; p < EK_PAD_SLOTS; p++) {
    for (u32 b = 0; b < EK_PAD_BUTTON_COUNT; b++) in->pads[p].buttons[b].transitions = 0;
  }
  in->mouse_delta = (ek_vec2_t){0};
  in->wheel = (ek_vec2_t){0};
  in->text_len = 0;
  in->text_dropped = 0;
  in->quit_requested = false;
  in->window_resized = false;
  in->monitors_changed = false;
  in->drop_count = 0;
  in->drops_lost = 0;
  in->drop_text_len = 0;
}

static void ek_input_drop(ek_input_t *in, const ek_event_t *ev, const sp_str_t *strings, u32 string_count) {
  if (ev->drop.path >= string_count) return;
  sp_str_t path = strings[ev->drop.path];
  if (in->drop_count == EK_INPUT_DROPS || path.len > EK_INPUT_DROP_BYTES - in->drop_text_len) {
    in->drops_lost++;
    return;
  }
  EK_MEM_COPY(in->drop_text + in->drop_text_len, path.data, path.len);
  in->drops[in->drop_count++] = (ek_input_drop_t){ .pos = { ev->drop.x, ev->drop.y }, .offset = in->drop_text_len,
                                                   .len = path.len };
  in->drop_text_len += path.len;
}

void ek_input_apply(ek_input_t *in, const ek_event_t *ev, const sp_str_t *strings, u32 string_count) {
  switch (ev->type) {
    case EK_EVENT_QUIT_REQUESTED:
      in->quit_requested = true;
      break;
    case EK_EVENT_WINDOW_RESIZED:
      in->window_resized |= in->window_width != ev->resize.width || in->window_height != ev->resize.height;
      in->window_width = ev->resize.width;
      in->window_height = ev->resize.height;
      break;
    case EK_EVENT_FOCUS_GAINED:
      in->focused = true;
      break;
    case EK_EVENT_WINDOW_SCALE_CHANGED:
      in->window_scale = ev->scale.scale;
      break;
    case EK_EVENT_KEY_DOWN: {
      if ((u32)ev->key.key >= EK_KEY_COUNT || ev->key.key == EK_KEY_UNKNOWN) break;
      ek_button_t *b = &in->keys[ev->key.key];
      in->mods = (in->mods & ~(u32)EK_MODS_LOCK) | (ev->key.mods & EK_MODS_LOCK);
      // A down for a key already held is a repeat, whatever the platform calls it.
      if (ev->key.repeat || b->down) {
        if (b->repeats < 255u) b->repeats++;
        break;
      }
      ek_input_set(b, true);
      if (ev->key.key == EK_KEY_CAPS_LOCK) in->mods ^= EK_MOD_CAPS_LOCK;
      if (ev->key.key == EK_KEY_NUM_LOCK) in->mods ^= EK_MOD_NUM_LOCK;
      ek_input_update_mods(in);
    } break;
    case EK_EVENT_KEY_UP:
      if ((u32)ev->key.key >= EK_KEY_COUNT || ev->key.key == EK_KEY_UNKNOWN) break;
      ek_input_set(&in->keys[ev->key.key], false);
      ek_input_update_mods(in);
      break;
    case EK_EVENT_TEXT:
      ek_input_text(in, ev->text.codepoint);
      break;
    case EK_EVENT_FILE_DROPPED:
      ek_input_drop(in, ev, strings, string_count);
      break;
    case EK_EVENT_MONITORS_CHANGED:
      in->monitors_changed = true;
      break;
    case EK_EVENT_MOUSE_MOVED:
      in->mouse_pos = (ek_vec2_t){ ev->mouse.x, ev->mouse.y };
      in->mouse_delta.x += ev->mouse.dx;
      in->mouse_delta.y += ev->mouse.dy;
      break;
    case EK_EVENT_MOUSE_DOWN:
    case EK_EVENT_MOUSE_UP:
      in->mouse_pos = (ek_vec2_t){ ev->mouse.x, ev->mouse.y };
      if ((u32)ev->mouse.button < EK_MOUSE_BUTTON_COUNT) {
        ek_input_set(&in->mouse[ev->mouse.button], ev->type == EK_EVENT_MOUSE_DOWN);
      }
      break;
    case EK_EVENT_MOUSE_ENTERED:
    case EK_EVENT_MOUSE_LEFT:
      in->mouse_pos = (ek_vec2_t){ ev->mouse.x, ev->mouse.y };
      break;
    case EK_EVENT_MOUSE_WHEEL:
      in->wheel.x += ev->wheel.x;
      in->wheel.y += ev->wheel.y;
      break;
    case EK_EVENT_PAD_CONNECTED:
      if (ev->pad.slot < EK_PAD_SLOTS) {
        in->pads[ev->pad.slot] = (ek_pad_state_t){ .connected = true, .kind = ev->pad.kind, .caps = ev->pad.caps };
      }
      break;
    case EK_EVENT_PAD_DISCONNECTED:
      if (ev->pad.slot < EK_PAD_SLOTS) {
        ek_pad_state_t *pad = &in->pads[ev->pad.slot];
        for (u32 b = 0; b < EK_PAD_BUTTON_COUNT; b++) ek_input_set(&pad->buttons[b], false);
        pad->connected = false;
        EK_MEM_ZERO(pad->axes, sizeof(pad->axes));
      }
      break;
    case EK_EVENT_PAD_DOWN:
    case EK_EVENT_PAD_UP:
      if (ev->pad.slot < EK_PAD_SLOTS && ev->pad.index < EK_PAD_BUTTON_COUNT && in->pads[ev->pad.slot].connected) {
        ek_input_set(&in->pads[ev->pad.slot].buttons[ev->pad.index], ev->type == EK_EVENT_PAD_DOWN);
      }
      break;
    case EK_EVENT_PAD_AXIS:
      if (ev->pad.slot < EK_PAD_SLOTS && ev->pad.index < EK_PAD_AXIS_COUNT && in->pads[ev->pad.slot].connected) {
        in->pads[ev->pad.slot].axes[ev->pad.index] = ev->pad.value;
      }
      break;
    case EK_EVENT_FOCUS_LOST:
      in->focused = false;
      // Platforms send KEY_UP for held keys before this; mouse buttons and
      // anything they missed are let go here, so nothing stays stuck down.
      for (u32 i = 0; i < EK_KEY_COUNT; i++) ek_input_set(&in->keys[i], false);
      for (u32 i = 0; i < EK_MOUSE_BUTTON_COUNT; i++) ek_input_set(&in->mouse[i], false);
      ek_input_update_mods(in);
      break;
    default:
      break;
  }
}

void ek_input_update(ek_input_t *in, ek_events_t events) {
  ek_input_begin_frame(in);
  for (u32 i = 0; i < events.count; i++) ek_input_apply(in, &events.items[i], events.strings, events.string_count);
}
