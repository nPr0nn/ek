// Input actions (ek_action.h).

#define EK_ACTION_DEADZONE 0.15f
#define EK_ACTION_ON  0.5f // an axis counts as pressed past this...
#define EK_ACTION_OFF 0.4f // ...until it comes back under this: no chatter at the edge

bool ek_action_bind(ek_actions_t *map, u32 action, ek_bind_t bind) {
  if (action >= EK_ACTIONS_MAX || bind.kind == EK_BIND_NONE) return false;
  ek_bind_t *b = map->actions[action].binds, *free_slot = NULL;
  for (u32 i = 0; i < EK_ACTION_BINDS; i++) {
    if (ek_bind_same(b[i], bind)) return true;
    if (b[i].kind == EK_BIND_NONE && !free_slot) free_slot = &b[i];
  }
  if (!free_slot) return false;
  *free_slot = bind;
  return true;
}

void ek_action_unbind(ek_actions_t *map, u32 action, ek_bind_t bind) {
  if (action >= EK_ACTIONS_MAX) return;
  ek_bind_t *b = map->actions[action].binds;
  for (u32 i = 0; i < EK_ACTION_BINDS; i++) {
    if (ek_bind_same(b[i], bind)) b[i] = (ek_bind_t){0};
  }
}

void ek_action_clear(ek_actions_t *map, u32 action) {
  if (action < EK_ACTIONS_MAX) EK_MEM_ZERO(map->actions[action].binds, sizeof(map->actions[action].binds));
}

u32 ek_action_find(const ek_actions_t *map, ek_bind_t bind) {
  if (bind.kind == EK_BIND_NONE) return EK_ACTIONS_MAX;
  for (u32 a = 0; a < EK_ACTIONS_MAX; a++) {
    for (u32 i = 0; i < EK_ACTION_BINDS; i++) {
      if (ek_bind_same(map->actions[a].binds[i], bind)) return a;
    }
  }
  return EK_ACTIONS_MAX;
}

typedef struct {
  bool digital, on;
  bool steady;  // held all through the frame
  bool tapped;  // went down during it
  f32 analog;
} ek_action_sum_t;

static void ek_action_button(ek_action_sum_t *sum, ek_button_t b) {
  sum->digital |= b.down;
  sum->on |= b.down;
  sum->steady |= b.down && !b.transitions;
  sum->tapped |= ek_button_pressed(b);
}

void ek_actions_apply(ek_actions_t *map, const ek_input_t *in, f32 dt) {
  u32 first = map->pad ? map->pad - 1u : 0u, last = map->pad ? EK_MIN(map->pad, EK_PAD_SLOTS) : EK_PAD_SLOTS;
  for (u32 a = 0; a < EK_ACTIONS_MAX; a++) {
    ek_action_state_t *s = &map->actions[a];
    ek_action_sum_t sum = {0};
    for (u32 i = 0; i < EK_ACTION_BINDS; i++) {
      ek_bind_t b = s->binds[i];
      if (b.kind == EK_BIND_KEY && b.code < EK_KEY_COUNT) ek_action_button(&sum, in->keys[b.code]);
      if (b.kind == EK_BIND_MOUSE && b.code < EK_MOUSE_BUTTON_COUNT) ek_action_button(&sum, in->mouse[b.code]);
      if (b.kind == EK_BIND_WHEEL && (b.code ? in->wheel.x : in->wheel.y) * (f32)b.sign > 0.0f) {
        sum.digital = sum.on = sum.tapped = true;
      }
      if (b.kind != EK_BIND_PAD && b.kind != EK_BIND_AXIS) continue;
      for (u32 p = first; p < last; p++) {
        if (!in->pads[p].connected) continue;
        if (b.kind == EK_BIND_PAD && b.code < EK_PAD_BUTTON_COUNT) ek_action_button(&sum, in->pads[p].buttons[b.code]);
        if (b.kind == EK_BIND_AXIS && b.code < EK_PAD_AXIS_COUNT) sum.analog = EK_MAX(sum.analog, EK_MIN(in->pads[p].axes[b.code] * (f32)b.sign, 1.0f));
      }
    }
    bool pushed = sum.analog > (s->down ? EK_ACTION_OFF : EK_ACTION_ON);
    bool was = s->down, down = sum.on || pushed;
    // Let go and pressed again within the frame, with nothing holding it meanwhile: a new press.
    bool again = was && down && sum.tapped && !sum.steady && !pushed;
    s->pressed = again || (!was && (down || sum.tapped));
    s->released = again || (!down && (was || s->pressed));
    if (s->pressed) s->seconds = 0.0f;
    else if (was) s->seconds += dt;
    s->down = down;
    s->digital = sum.digital ? 1.0f : 0.0f;
    s->analog = sum.analog;
  }
}

static f32 ek_action_dead(const ek_actions_t *map) {
  return map->deadzone > 0.0f ? EK_MIN(map->deadzone, 0.9f) : EK_ACTION_DEADZONE;
}

f32 ek_action_value(const ek_actions_t *map, u32 action) {
  if (action >= EK_ACTIONS_MAX) return 0.0f;
  const ek_action_state_t *s = &map->actions[action];
  f32 dead = ek_action_dead(map);
  return EK_MAX(s->digital, EK_CLAMP((s->analog - dead) / (1.0f - dead), 0.0f, 1.0f));
}

ek_vec2_t ek_action_vec2(const ek_actions_t *map, u32 left, u32 right, u32 up, u32 down) {
  static const ek_action_state_t none = {0};
  const ek_action_state_t *l = left < EK_ACTIONS_MAX ? &map->actions[left] : &none;
  const ek_action_state_t *r = right < EK_ACTIONS_MAX ? &map->actions[right] : &none;
  const ek_action_state_t *u = up < EK_ACTIONS_MAX ? &map->actions[up] : &none;
  const ek_action_state_t *d = down < EK_ACTIONS_MAX ? &map->actions[down] : &none;
  ek_vec2_t keys = { r->digital - l->digital, d->digital - u->digital };
  if (keys.x != 0.0f && keys.y != 0.0f) keys = (ek_vec2_t){ keys.x * 0.70710678f, keys.y * 0.70710678f };
  ek_vec2_t stick = { r->analog - l->analog, d->analog - u->analog };
  f32 len = ek_sqrtf(stick.x * stick.x + stick.y * stick.y), dead = ek_action_dead(map);
  if (len <= dead) return keys;
  f32 travel = EK_MIN((len - dead) / (1.0f - dead), 1.0f);
  if ((keys.x != 0.0f || keys.y != 0.0f) && travel < 1.0f) return keys;
  return (ek_vec2_t){ stick.x / len * travel, stick.y / len * travel };
}

bool ek_bind_capture(const ek_input_t *in, ek_bind_t *out) {
  for (u32 k = 0; k < EK_KEY_COUNT; k++) {
    if (ek_button_pressed(in->keys[k])) return *out = ek_bind_key((ek_key_t)k), true;
  }
  for (u32 b = 0; b < EK_MOUSE_BUTTON_COUNT; b++) {
    if (ek_button_pressed(in->mouse[b])) return *out = ek_bind_mouse((ek_mouse_button_t)b), true;
  }
  if (in->wheel.y != 0.0f) return *out = ek_bind_wheel(false, in->wheel.y < 0.0f ? -1 : 1), true;
  if (in->wheel.x != 0.0f) return *out = ek_bind_wheel(true, in->wheel.x < 0.0f ? -1 : 1), true;
  for (u32 p = 0; p < EK_PAD_SLOTS; p++) {
    if (!in->pads[p].connected) continue;
    for (u32 b = 0; b < EK_PAD_BUTTON_COUNT; b++) {
      if (ek_button_pressed(in->pads[p].buttons[b])) return *out = ek_bind_pad((ek_pad_button_t)b), true;
    }
    for (u32 a = 0; a <= EK_PAD_AXIS_RIGHT_TRIGGER; a++) { // sticks and triggers, not motion
      f32 v = in->pads[p].axes[a];
      if (ek_absf(v) > 0.6f) return *out = ek_bind_axis((ek_pad_axis_t)a, v < 0.0f ? -1 : 1), true;
    }
  }
  return false;
}

// ---------------------------------------------------------------------------
// Text

static const c8 *const ek_bind_kinds[] = { "", "key", "mouse", "pad", "axis", "wheel" };
static const c8 *const ek_bind_mouse_names[] = { "LEFT", "RIGHT", "MIDDLE", "BACK", "FORWARD" };
static const c8 *const ek_bind_wheel_names[] = { "Y", "X" };

static u32 ek_bind_codes(u32 kind) {
  switch (kind) {
    case EK_BIND_KEY:   return EK_KEY_COUNT;
    case EK_BIND_MOUSE: return EK_MOUSE_BUTTON_COUNT;
    case EK_BIND_PAD:   return EK_PAD_BUTTON_COUNT;
    case EK_BIND_AXIS:  return EK_PAD_AXIS_COUNT;
    case EK_BIND_WHEEL: return 2;
    default:            return 0;
  }
}

static const c8 *ek_bind_code_name(u32 kind, u32 code) {
  if (code >= ek_bind_codes(kind)) return "";
  switch (kind) {
    case EK_BIND_KEY:   return ek_key_name((ek_key_t)code);
    case EK_BIND_MOUSE: return ek_bind_mouse_names[code];
    case EK_BIND_PAD:   return ek_pad_button_name((ek_pad_button_t)code);
    case EK_BIND_AXIS:  return ek_pad_axis_name((ek_pad_axis_t)code);
    default:            return ek_bind_wheel_names[code];
  }
}

// Appends s; past cap only the length counts.
static void ek_action_put(c8 *out, u64 cap, u64 *len, const c8 *s) {
  for (; *s; s++, (*len)++) {
    if (*len < cap) out[*len] = *s;
  }
}

sp_str_t ek_actions_write(ek_arena_t *arena, const ek_actions_t *map, const char *const *names, u32 count) {
  c8 *out = NULL;
  u64 cap = 0, len = 0;
  for (u32 pass = 0; pass < 2; pass++) { // measure, then write
    len = 0;
    for (u32 a = 0; a < EK_MIN(count, EK_ACTIONS_MAX); a++) {
      ek_action_put(out, cap, &len, names[a]);
      ek_action_put(out, cap, &len, " =");
      bool first = true;
      for (u32 i = 0; i < EK_ACTION_BINDS; i++) {
        ek_bind_t b = map->actions[a].binds[i];
        const c8 *code = ek_bind_code_name(b.kind, b.code);
        if (!code[0]) continue;
        ek_action_put(out, cap, &len, first ? " " : ", ");
        ek_action_put(out, cap, &len, ek_bind_kinds[b.kind]);
        ek_action_put(out, cap, &len, " ");
        ek_action_put(out, cap, &len, code);
        if (b.sign) ek_action_put(out, cap, &len, b.sign < 0 ? " -" : " +");
        first = false;
      }
      ek_action_put(out, cap, &len, "\n");
    }
    if (!pass) {
      cap = len;
      out = EK_PUSH_ARRAY(arena, c8, len + 1u);
    }
  }
  return (sp_str_t){ .data = out, .len = (u32)len };
}

// The next word up to one of the ends (not taken); blanks around it dropped.
static sp_str_t ek_action_word(sp_str_t text, u64 *at, const c8 *ends) {
  while (*at < text.len && (text.data[*at] == ' ' || text.data[*at] == '\t' || text.data[*at] == '\r')) (*at)++;
  u64 start = *at;
  for (; *at < text.len; (*at)++) {
    c8 c = text.data[*at];
    bool end = false;
    for (const c8 *q = ends; *q; q++) end |= c == *q;
    if (end) break;
  }
  u64 stop = *at;
  while (stop > start && (text.data[stop - 1] == ' ' || text.data[stop - 1] == '\t' || text.data[stop - 1] == '\r')) stop--;
  return (sp_str_t){ .data = text.data + start, .len = (u32)(stop - start) };
}

static bool ek_action_is(sp_str_t s, const c8 *name) {
  u32 i = 0;
  for (; i < s.len && name[i]; i++) {
    if (s.data[i] != name[i]) return false;
  }
  return i == s.len && !name[i] && i > 0;
}

u32 ek_actions_read(ek_actions_t *map, sp_str_t text, const char *const *names, u32 count) {
  u32 found = 0;
  for (u64 at = 0; at < text.len; at++) { // at++: past the newline
    sp_str_t name = ek_action_word(text, &at, "=\n");
    u32 action = 0;
    count = EK_MIN(count, EK_ACTIONS_MAX);
    while (action < count && !ek_action_is(name, names[action])) action++;
    bool known = at < text.len && text.data[at] == '=' && action < count;
    if (known) {
      ek_action_clear(map, action);
      found++;
    }
    while (at < text.len && text.data[at] != '\n') {
      at++; // the = or the comma
      sp_str_t kind = ek_action_word(text, &at, " ,\n"), code = ek_action_word(text, &at, " ,\n"), sign = ek_action_word(text, &at, ",\n");
      if (!known) continue;
      u32 k = EK_BIND_KEY;
      while (k <= EK_BIND_WHEEL && !ek_action_is(kind, ek_bind_kinds[k])) k++;
      if (k > EK_BIND_WHEEL) continue;
      u32 c = 0;
      while (c < ek_bind_codes(k) && !ek_action_is(code, ek_bind_code_name(k, c))) c++;
      if (c == ek_bind_codes(k)) continue;
      bool way = k == EK_BIND_AXIS || k == EK_BIND_WHEEL;
      ek_action_bind(map, action, (ek_bind_t){ (u16)k, way ? (ek_action_is(sign, "-") ? -1 : 1) : 0, c });
    }
  }
  return found;
}
