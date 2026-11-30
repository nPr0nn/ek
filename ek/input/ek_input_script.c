// Input scripts (ek_input_script.h).

#define EK_SCRIPT_MAX_TOKENS 12u

static const f64 ek_script_pow10[23] = {
  1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,  1e8,  1e9,  1e10, 1e11,
  1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22,
};

static const c8 ek_script_hex[] = "0123456789ABCDEF";

static const c8 *const ek_script_buttons[EK_MOUSE_BUTTON_COUNT] = { "left", "right", "middle", "back", "forward" };

static const struct {
  const c8 *name;
  u32 bit;
} ek_script_mods[] = {
  { "shift", EK_MOD_SHIFT }, { "ctrl", EK_MOD_CTRL }, { "alt", EK_MOD_ALT },
  { "super", EK_MOD_SUPER }, { "caps", EK_MOD_CAPS_LOCK }, { "num", EK_MOD_NUM_LOCK },
};

static const struct {
  const c8 *name;
  u32 bit;
} ek_script_pad_caps[] = {
  { "rumble", EK_PAD_CAP_RUMBLE }, { "light", EK_PAD_CAP_LIGHT }, { "motion", EK_PAD_CAP_MOTION },
  { "touchpad", EK_PAD_CAP_TOUCHPAD },
};

static bool ek_script_ieq(sp_str_t a, const c8 *b) {
  u64 i = 0;
  for (; i < a.len && b[i]; i++) {
    c8 x = a.data[i], y = b[i];
    if (x >= 'a' && x <= 'z') x = (c8)(x - 32);
    if (y >= 'a' && y <= 'z') y = (c8)(y - 32);
    if (x != y) return false;
  }
  return i == a.len && !b[i];
}

static u32 ek_script_f32_bits(f32 v) {
  u32 bits;
  EK_MEM_COPY(&bits, &v, 4);
  return bits;
}

// ---------------------------------------------------------------------------
// Floats

bool ek_script_parse_f32(sp_str_t t, f32 *out) {
  if (t.len == 13 && sp_mem_is_equal(t.data, "bits:", 5)) {
    u32 bits = 0;
    for (u32 i = 5; i < 13; i++) {
      c8 c = t.data[i];
      u32 d;
      if (c >= '0' && c <= '9') d = (u32)(c - '0');
      else if (c >= 'a' && c <= 'f') d = (u32)(c - 'a') + 10u;
      else if (c >= 'A' && c <= 'F') d = (u32)(c - 'A') + 10u;
      else return false;
      bits = bits << 4 | d;
    }
    EK_MEM_COPY(out, &bits, 4);
    return true;
  }
  u64 i = 0;
  bool neg = false;
  if (i < t.len && (t.data[i] == '-' || t.data[i] == '+')) {
    neg = t.data[i] == '-';
    i++;
  }
  u64 m = 0;
  u32 digits = 0, frac = 0;
  bool dot = false;
  for (; i < t.len; i++) {
    c8 c = t.data[i];
    if (c == '.' && !dot) {
      dot = true;
      continue;
    }
    if (c < '0' || c > '9' || digits == 19) return false;
    m = m * 10u + (u64)(c - '0');
    digits++;
    if (dot) frac++;
  }
  if (!digits || frac >= EK_ARRAY_COUNT(ek_script_pow10)) return false;
  // One correctly rounded division, then one rounding to f32: the same bits
  // on every platform (and ek_script_f32 checks them).
  f64 v = (f64)m / ek_script_pow10[frac];
  *out = (f32)(neg ? -v : v);
  return true;
}

// m with k decimals: 5, 2 -> "0.05".
static sp_str_t ek_script_fixed(c8 buf[32], bool neg, u64 m, u32 k) {
  c8 digits[24];
  u32 n = 0;
  do {
    digits[n++] = (c8)('0' + m % 10u);
    m /= 10u;
  } while (m);
  while (n <= k) digits[n++] = '0';
  u32 len = 0;
  if (neg) buf[len++] = '-';
  for (u32 i = n; i > 0; i--) {
    if (i == k && k) buf[len++] = '.';
    buf[len++] = digits[i - 1];
  }
  return (sp_str_t){ .data = buf, .len = len };
}

sp_str_t ek_script_f32(f32 value, c8 buf[32]) {
  u32 bits = ek_script_f32_bits(value);
  if (((bits >> 23) & 0xFFu) != 0xFFu) { // finite
    bool neg = bits >> 31;
    f64 a = neg ? -(f64)value : (f64)value;
    for (u32 k = 0; k <= 12; k++) {
      f64 scaled = a * ek_script_pow10[k];
      if (scaled >= 1e15) break;
      sp_str_t s = ek_script_fixed(buf, neg, (u64)(scaled + 0.5), k);
      f32 back;
      if (ek_script_parse_f32(s, &back) && ek_script_f32_bits(back) == bits) return s;
    }
  }
  EK_MEM_COPY(buf, "bits:", 5);
  for (u32 i = 0; i < 8; i++) buf[5 + i] = ek_script_hex[(bits >> (28 - 4 * i)) & 0xFu];
  return (sp_str_t){ .data = buf, .len = 13 };
}

// ---------------------------------------------------------------------------
// Writing

static void ek_script_put(ek_script_text_t *o, const c8 *s, u64 n) {
  if (o->full || o->len + n > o->cap) {
    o->full = true;
    return;
  }
  EK_MEM_COPY(o->data + o->len, s, n);
  o->len += n;
}

static void ek_script_put_cstr(ek_script_text_t *o, const c8 *s) {
  ek_script_put(o, s, sp_cstr_len(s));
}

static void ek_script_put_u64(ek_script_text_t *o, u64 v) {
  c8 digits[24];
  u32 n = 0;
  do {
    digits[n++] = (c8)('0' + v % 10u);
    v /= 10u;
  } while (v);
  c8 out[24];
  for (u32 i = 0; i < n; i++) out[i] = digits[n - 1 - i];
  ek_script_put(o, out, n);
}

static void ek_script_put_f32(ek_script_text_t *o, f32 v) {
  c8 buf[32];
  sp_str_t s = ek_script_f32(v, buf);
  ek_script_put(o, s.data, s.len);
}

// " x y" for a position.
static void ek_script_put_xy(ek_script_text_t *o, f32 x, f32 y) {
  ek_script_put(o, " ", 1);
  ek_script_put_f32(o, x);
  ek_script_put(o, " ", 1);
  ek_script_put_f32(o, y);
}

static void ek_script_put_mods(ek_script_text_t *o, u32 mods) {
  if (!mods) return;
  ek_script_put_cstr(o, " mods ");
  bool first = true;
  for (u32 i = 0; i < EK_ARRAY_COUNT(ek_script_mods); i++) {
    if (!(mods & ek_script_mods[i].bit)) continue;
    if (!first) ek_script_put(o, "+", 1);
    ek_script_put_cstr(o, ek_script_mods[i].name);
    first = false;
  }
}

static void ek_script_put_pad_caps(ek_script_text_t *o, u32 caps) {
  if (!caps) return;
  ek_script_put_cstr(o, " caps ");
  bool first = true;
  for (u32 i = 0; i < EK_ARRAY_COUNT(ek_script_pad_caps); i++) {
    if (!(caps & ek_script_pad_caps[i].bit)) continue;
    if (!first) ek_script_put(o, "+", 1);
    ek_script_put_cstr(o, ek_script_pad_caps[i].name);
    first = false;
  }
}

static void ek_script_put_line_start(ek_script_text_t *o, u64 frame, const c8 *command) {
  ek_script_put_u64(o, frame);
  ek_script_put(o, " ", 1);
  ek_script_put_cstr(o, command);
}

static void ek_script_put_codepoint(ek_script_text_t *o, u32 cp) {
  if (cp == '"' || cp == '\\') {
    c8 esc[2] = { '\\', (c8)cp };
    ek_script_put(o, esc, 2);
  } else if (cp < 0x20 || cp == 0x7F || (cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) {
    ek_script_put_cstr(o, "\\u{");
    c8 digits[8];
    u32 n = 0;
    do {
      digits[n++] = ek_script_hex[cp & 0xFu];
      cp >>= 4;
    } while (cp);
    for (u32 i = n; i > 0; i--) ek_script_put(o, &digits[i - 1], 1);
    ek_script_put(o, "}", 1);
  } else {
    c8 utf8[4];
    u8 len = sp_utf8_encode(cp, utf8);
    ek_script_put(o, utf8, len);
  }
}

void ek_script_write_header(ek_script_text_t *out, u32 width, u32 height, f32 scale) {
  ek_script_put_cstr(out, "# ek input script (recorded): <frame> <command> [arguments], see ek/input/ek_input_script.h\n");
  ek_script_put_cstr(out, "0 resize ");
  ek_script_put_u64(out, width);
  ek_script_put(out, " ", 1);
  ek_script_put_u64(out, height);
  ek_script_put_cstr(out, "\n0 scale ");
  ek_script_put_f32(out, scale);
  ek_script_put(out, "\n", 1);
}

void ek_script_write_frame(ek_script_text_t *o, u64 frame, f32 dt, f32 prev_dt, ek_events_t events) {
  if (ek_script_f32_bits(dt) != ek_script_f32_bits(prev_dt)) {
    ek_script_put_line_start(o, frame, "dt ");
    ek_script_put_f32(o, dt);
    ek_script_put(o, "\n", 1);
  }
  for (u32 i = 0; i < events.count; i++) {
    const ek_event_t *ev = &events.items[i];
    switch (ev->type) {
      case EK_EVENT_QUIT_REQUESTED:       ek_script_put_line_start(o, frame, "quit"); break;
      case EK_EVENT_WINDOW_STATE_CHANGED: ek_script_put_line_start(o, frame, "window_state"); break;
      case EK_EVENT_FOCUS_GAINED:         ek_script_put_line_start(o, frame, "focus_gained"); break;
      case EK_EVENT_FOCUS_LOST:           ek_script_put_line_start(o, frame, "focus_lost"); break;
      case EK_EVENT_WINDOW_RESIZED:
        ek_script_put_line_start(o, frame, "resize ");
        ek_script_put_u64(o, ev->resize.width);
        ek_script_put(o, " ", 1);
        ek_script_put_u64(o, ev->resize.height);
        break;
      case EK_EVENT_WINDOW_SCALE_CHANGED:
        ek_script_put_line_start(o, frame, "scale ");
        ek_script_put_f32(o, ev->scale.scale);
        break;
      case EK_EVENT_KEY_DOWN:
      case EK_EVENT_KEY_UP:
        if ((u32)ev->key.key >= EK_KEY_COUNT || ev->key.key == EK_KEY_UNKNOWN) continue;
        ek_script_put_line_start(o, frame, ev->type == EK_EVENT_KEY_DOWN ? "key_down " : "key_up ");
        ek_script_put_cstr(o, ek_key_name(ev->key.key));
        if (ev->type == EK_EVENT_KEY_DOWN && ev->key.repeat) ek_script_put_cstr(o, " repeat");
        ek_script_put_mods(o, ev->key.mods);
        break;
      case EK_EVENT_TEXT:
        // A run of characters becomes one line.
        ek_script_put_line_start(o, frame, "text \"");
        ek_script_put_codepoint(o, ev->text.codepoint);
        while (i + 1 < events.count && events.items[i + 1].type == EK_EVENT_TEXT) {
          ek_script_put_codepoint(o, events.items[++i].text.codepoint);
        }
        ek_script_put(o, "\"", 1);
        break;
      case EK_EVENT_MOUSE_MOVED:
        ek_script_put_line_start(o, frame, "mouse_move");
        ek_script_put_xy(o, ev->mouse.x, ev->mouse.y);
        ek_script_put_xy(o, ev->mouse.dx, ev->mouse.dy);
        break;
      case EK_EVENT_MOUSE_DOWN:
      case EK_EVENT_MOUSE_UP:
        if ((u32)ev->mouse.button >= EK_MOUSE_BUTTON_COUNT) continue;
        ek_script_put_line_start(o, frame, ev->type == EK_EVENT_MOUSE_DOWN ? "mouse_down " : "mouse_up ");
        ek_script_put_cstr(o, ek_script_buttons[ev->mouse.button]);
        ek_script_put_xy(o, ev->mouse.x, ev->mouse.y);
        ek_script_put_mods(o, ev->mouse.mods);
        break;
      case EK_EVENT_MOUSE_WHEEL:
        ek_script_put_line_start(o, frame, "wheel");
        ek_script_put_xy(o, ev->wheel.x, ev->wheel.y);
        break;
      case EK_EVENT_MOUSE_ENTERED:
      case EK_EVENT_MOUSE_LEFT:
        ek_script_put_line_start(o, frame, ev->type == EK_EVENT_MOUSE_ENTERED ? "mouse_enter" : "mouse_leave");
        ek_script_put_xy(o, ev->mouse.x, ev->mouse.y);
        break;
      case EK_EVENT_PAD_CONNECTED:
        if (ev->pad.slot >= EK_PAD_SLOTS || (u32)ev->pad.kind >= EK_PAD_KIND_COUNT) continue;
        ek_script_put_line_start(o, frame, "pad_connect ");
        ek_script_put_u64(o, ev->pad.slot);
        ek_script_put(o, " ", 1);
        ek_script_put_cstr(o, ek_pad_kind_name(ev->pad.kind));
        ek_script_put_pad_caps(o, ev->pad.caps);
        break;
      case EK_EVENT_PAD_DISCONNECTED:
        if (ev->pad.slot >= EK_PAD_SLOTS) continue;
        ek_script_put_line_start(o, frame, "pad_disconnect ");
        ek_script_put_u64(o, ev->pad.slot);
        break;
      case EK_EVENT_PAD_DOWN:
      case EK_EVENT_PAD_UP:
        if (ev->pad.slot >= EK_PAD_SLOTS || ev->pad.index >= EK_PAD_BUTTON_COUNT) continue;
        ek_script_put_line_start(o, frame, ev->type == EK_EVENT_PAD_DOWN ? "pad_down " : "pad_up ");
        ek_script_put_u64(o, ev->pad.slot);
        ek_script_put(o, " ", 1);
        ek_script_put_cstr(o, ek_pad_button_name((ek_pad_button_t)ev->pad.index));
        break;
      case EK_EVENT_MONITORS_CHANGED: ek_script_put_line_start(o, frame, "monitors_changed"); break;
      case EK_EVENT_FILE_DROPPED: {
        if (ev->drop.path >= events.string_count) continue;
        sp_str_t path = events.strings[ev->drop.path];
        bool plain = path.len > 0;
        for (u32 c = 0; c < path.len && plain; c++) plain = path.data[c] != '"' && path.data[c] != '\n' && path.data[c] != '\r';
        if (!plain) continue; // the format can't hold it
        ek_script_put_line_start(o, frame, "drop");
        ek_script_put_xy(o, ev->drop.x, ev->drop.y);
        ek_script_put(o, " \"", 2);
        ek_script_put(o, path.data, path.len);
        ek_script_put(o, "\"", 1);
      } break;
      case EK_EVENT_PAD_AXIS:
        if (ev->pad.slot >= EK_PAD_SLOTS || ev->pad.index >= EK_PAD_AXIS_COUNT) continue;
        ek_script_put_line_start(o, frame, "pad_axis ");
        ek_script_put_u64(o, ev->pad.slot);
        ek_script_put(o, " ", 1);
        ek_script_put_cstr(o, ek_pad_axis_name((ek_pad_axis_t)ev->pad.index));
        ek_script_put(o, " ", 1);
        ek_script_put_f32(o, ev->pad.value);
        break;
      default:
        continue;
    }
    ek_script_put(o, "\n", 1);
  }
}

// ---------------------------------------------------------------------------
// Parsing. Two passes over the text: the first counts items, the second
// stores them in one array of exactly that size.

typedef struct {
  sp_str_t s;
  bool quoted; // s is the inside of "..."
} ek_script_token_t;

typedef struct {
  ek_script_item_t *items; // NULL: counting pass
  u64 count;
  u64 order; // items so far, for a stable sort
  u32 line;
  u64 frame; // the previous line's frame, for +N
  f32 mouse_x, mouse_y;
  ek_script_error_t *error;
  bool failed;
  ek_script_item_t discard; // the counting pass writes items here
} ek_script_parser_t;

// Fails the parse and returns from the (void) caller.
#define EK_SCRIPT_FAIL(ps, what, token) \
  do {                                  \
    ek_script_fail((ps), (what), (token)); \
    return;                             \
  } while (0)

static void ek_script_fail(ek_script_parser_t *ps, const c8 *what, sp_str_t token) {
  if (ps->failed) return;
  ps->failed = true;
  if (!ps->error) return;
  ps->error->line = ps->line;
  sp_str_r r = sp_fmt_buf(ps->error->message, sizeof(ps->error->message) - 1, "line {}: {} '{}'",
                          sp_fmt_uint(ps->line), sp_fmt_cstr(what), sp_fmt_str(token));
  ps->error->message[r.err ? 0 : r.value.len] = '\0';
}

static ek_script_item_t *ek_script_add(ek_script_parser_t *ps, u64 frame, ek_script_kind_t kind) {
  ek_script_item_t *item = ps->items ? &ps->items[ps->count] : &ps->discard;
  ps->count++;
  *item = (ek_script_item_t){ .frame = frame, .kind = kind, .line = ps->line };
  return item;
}

static void ek_script_event(ek_script_parser_t *ps, u64 frame, ek_event_t event) {
  ek_script_add(ps, frame, EK_SCRIPT_EVENT)->event = event;
}

static bool ek_script_u64(sp_str_t t, u64 *out) {
  if (!t.len || t.len > 19) return false;
  u64 v = 0;
  for (u64 i = 0; i < t.len; i++) {
    if (t.data[i] < '0' || t.data[i] > '9') return false;
    v = v * 10u + (u64)(t.data[i] - '0');
  }
  *out = v;
  return true;
}

static bool ek_script_u32(sp_str_t t, u32 *out) {
  u64 v = 0;
  if (!ek_script_u64(t, &v) || v > 0xFFFFFFFFu) return false;
  *out = (u32)v;
  return true;
}

static bool ek_script_key(sp_str_t t, ek_key_t *out) {
  for (u32 k = 1; k < EK_KEY_COUNT; k++) {
    if (ek_script_ieq(t, ek_key_name((ek_key_t)k))) {
      *out = (ek_key_t)k;
      return true;
    }
  }
  return false;
}

static bool ek_script_button(sp_str_t t, ek_mouse_button_t *out) {
  for (u32 b = 0; b < EK_MOUSE_BUTTON_COUNT; b++) {
    if (ek_script_ieq(t, ek_script_buttons[b])) {
      *out = (ek_mouse_button_t)b;
      return true;
    }
  }
  return false;
}

static bool ek_script_pad_slot(sp_str_t t, u32 *out) {
  return ek_script_u32(t, out) && *out < EK_PAD_SLOTS;
}

static bool ek_script_pad_button(sp_str_t t, ek_pad_button_t *out) {
  for (u32 b = 0; b < EK_PAD_BUTTON_COUNT; b++) {
    if (ek_script_ieq(t, ek_pad_button_name((ek_pad_button_t)b))) {
      *out = (ek_pad_button_t)b;
      return true;
    }
  }
  return false;
}

static bool ek_script_pad_axis(sp_str_t t, ek_pad_axis_t *out) {
  for (u32 a = 0; a < EK_PAD_AXIS_COUNT; a++) {
    if (ek_script_ieq(t, ek_pad_axis_name((ek_pad_axis_t)a))) {
      *out = (ek_pad_axis_t)a;
      return true;
    }
  }
  return false;
}

static bool ek_script_pad_kind(sp_str_t t, ek_pad_kind_t *out) {
  for (u32 k = 0; k < EK_PAD_KIND_COUNT; k++) {
    if (ek_script_ieq(t, ek_pad_kind_name((ek_pad_kind_t)k))) {
      *out = (ek_pad_kind_t)k;
      return true;
    }
  }
  return false;
}

static bool ek_script_parse_pad_caps(sp_str_t t, u32 *out) {
  u32 caps = 0;
  u64 start = 0;
  for (u64 i = 0; i <= t.len; i++) {
    if (i < t.len && t.data[i] != '+') continue;
    sp_str_t part = { .data = t.data + start, .len = (u32)(i - start) };
    bool found = false;
    for (u32 c = 0; c < EK_ARRAY_COUNT(ek_script_pad_caps); c++) {
      if (ek_script_ieq(part, ek_script_pad_caps[c].name)) {
        caps |= ek_script_pad_caps[c].bit;
        found = true;
      }
    }
    if (!found) return false;
    start = i + 1;
  }
  *out = caps;
  return true;
}

static bool ek_script_parse_mods(sp_str_t t, u32 *out) {
  u32 mods = 0;
  u64 start = 0;
  if (sp_str_equal_cstr(t, "0")) {
    *out = 0;
    return true;
  }
  for (u64 i = 0; i <= t.len; i++) {
    if (i < t.len && t.data[i] != '+') continue;
    sp_str_t part = { .data = t.data + start, .len = (u32)(i - start) };
    bool found = false;
    for (u32 m = 0; m < EK_ARRAY_COUNT(ek_script_mods); m++) {
      if (ek_script_ieq(part, ek_script_mods[m].name)) {
        mods |= ek_script_mods[m].bit;
        found = true;
      }
    }
    if (!found) return false;
    start = i + 1;
  }
  *out = mods;
  return true;
}

// Typed text: escapes and UTF-8 to one TEXT event per codepoint.
static void ek_script_text(ek_script_parser_t *ps, u64 frame, ek_script_token_t tok) {
  sp_str_t s = tok.s;
  for (u64 i = 0; i < s.len;) {
    u32 cp = 0;
    u8 c = (u8)s.data[i];
    if (c == '\\') {
      if (i + 1 >= s.len) EK_SCRIPT_FAIL(ps, "unfinished escape in", s);
      c8 e = s.data[i + 1];
      i += 2;
      if (e == '"' || e == '\\') cp = (u32)e;
      else if (e == 'n') cp = '\n';
      else if (e == 't') cp = '\t';
      else if (e == 'u' && i < s.len && s.data[i] == '{') {
        u64 j = i + 1;
        u32 v = 0, n = 0;
        for (; j < s.len && s.data[j] != '}'; j++, n++) {
          c8 h = s.data[j];
          u32 d = h >= '0' && h <= '9' ? (u32)(h - '0') : h >= 'a' && h <= 'f' ? (u32)(h - 'a') + 10u
                : h >= 'A' && h <= 'F' ? (u32)(h - 'A') + 10u : 99u;
          if (d > 15u || n == 6) EK_SCRIPT_FAIL(ps, "bad \\u{...} escape in", s);
          v = v << 4 | d;
        }
        if (j >= s.len || !n || v > 0x10FFFFu) EK_SCRIPT_FAIL(ps, "bad \\u{...} escape in", s);
        cp = v;
        i = j + 1;
      } else {
        EK_SCRIPT_FAIL(ps, "unknown escape in", s);
      }
    } else {
      u8 n = sp_utf8_num_bytes_from_byte(c);
      if (!n || i + n > s.len) EK_SCRIPT_FAIL(ps, "invalid UTF-8 in", s);
      cp = sp_utf8_decode(s.data + i);
      i += n;
    }
    ek_script_event(ps, frame, (ek_event_t){ .type = EK_EVENT_TEXT, .text.codepoint = cp });
  }
}

// Splits a line into tokens; false (and an error) when a quote is unclosed or
// there are too many. A # outside quotes ends the line.
static bool ek_script_tokens(ek_script_parser_t *ps, sp_str_t line, ek_script_token_t *tokens, u32 *count) {
  *count = 0;
  u64 i = 0;
  while (i < line.len) {
    c8 c = line.data[i];
    if (c == ' ' || c == '\t' || c == '\r') {
      i++;
      continue;
    }
    if (c == '#') break;
    if (*count == EK_SCRIPT_MAX_TOKENS) {
      ek_script_fail(ps, "too many arguments on", line);
      return false;
    }
    ek_script_token_t *t = &tokens[(*count)++];
    if (c == '"') {
      u64 j = i + 1;
      while (j < line.len && line.data[j] != '"') j += line.data[j] == '\\' ? 2u : 1u;
      if (j >= line.len) {
        ek_script_fail(ps, "unclosed quote in", line);
        return false;
      }
      *t = (ek_script_token_t){ .s = { .data = line.data + i + 1, .len = (u32)(j - i - 1) }, .quoted = true };
      i = j + 1;
    } else {
      u64 j = i;
      while (j < line.len && line.data[j] != ' ' && line.data[j] != '\t' && line.data[j] != '\r') j++;
      *t = (ek_script_token_t){ .s = { .data = line.data + i, .len = (u32)(j - i) } };
      i = j;
    }
  }
  return true;
}

static bool ek_script_is(ek_script_token_t t, const c8 *word) {
  return !t.quoted && sp_str_equal_cstr(t.s, word);
}

// Optional trailing words: "repeat" and "mods <m>".
static bool ek_script_options(ek_script_parser_t *ps, const ek_script_token_t *tok, u32 from, u32 count, bool *repeat,
                              u32 *mods) {
  for (u32 i = from; i < count; i++) {
    if (repeat && ek_script_is(tok[i], "repeat")) {
      *repeat = true;
    } else if (ek_script_is(tok[i], "mods") && i + 1 < count) {
      if (!ek_script_parse_mods(tok[++i].s, mods)) {
        ek_script_fail(ps, "unknown modifier in", tok[i].s);
        return false;
      }
    } else {
      ek_script_fail(ps, "unexpected", tok[i].s);
      return false;
    }
  }
  return true;
}

static bool ek_script_floats(ek_script_parser_t *ps, const ek_script_token_t *tok, u32 from, u32 n, f32 *out) {
  for (u32 i = 0; i < n; i++) {
    if (!ek_script_parse_f32(tok[from + i].s, &out[i])) {
      ek_script_fail(ps, "not a number:", tok[from + i].s);
      return false;
    }
  }
  return true;
}

static bool ek_script_is_number(ek_script_token_t t) {
  f32 v;
  return !t.quoted && ek_script_parse_f32(t.s, &v);
}

static void ek_script_line(ek_script_parser_t *ps, sp_str_t line) {
  ek_script_token_t tok[EK_SCRIPT_MAX_TOKENS];
  u32 n = 0;
  if (!ek_script_tokens(ps, line, tok, &n) || n == 0) return;
  if (n < 2) EK_SCRIPT_FAIL(ps, "a frame and a command, not", line);

  u64 frame = 0;
  sp_str_t ft = tok[0].s;
  bool relative = ft.len && ft.data[0] == '+';
  if (relative) ft = (sp_str_t){ .data = ft.data + 1, .len = ft.len - 1 };
  if (tok[0].quoted || !ek_script_u64(ft, &frame)) EK_SCRIPT_FAIL(ps, "not a frame number:", tok[0].s);
  if (relative) frame += ps->frame;
  ps->frame = frame;

  sp_str_t cmd = tok[1].s;
  u32 args = n - 2;
  const ek_script_token_t *a = tok + 2;
  f32 v[4];

  if (sp_str_equal_cstr(cmd, "dt") || sp_str_equal_cstr(cmd, "fps")) {
    if (args != 1 || !ek_script_floats(ps, a, 0, 1, v)) EK_SCRIPT_FAIL(ps, "dt and fps take one number:", line);
    bool fps = sp_str_equal_cstr(cmd, "fps");
    if (!(v[0] > 0.0f)) EK_SCRIPT_FAIL(ps, "must be above zero:", a[0].s);
    ek_script_add(ps, frame, EK_SCRIPT_DT)->dt = fps ? (f32)(1.0 / (f64)v[0]) : v[0];
  } else if (sp_str_equal_cstr(cmd, "screenshot")) {
    if (args != 1 || !a[0].s.len) EK_SCRIPT_FAIL(ps, "screenshot takes a path:", line);
    ek_script_add(ps, frame, EK_SCRIPT_SCREENSHOT)->path = a[0].s;
  } else if (sp_str_equal_cstr(cmd, "drop")) {
    if (args != 3 || !ek_script_floats(ps, a, 0, 2, v) || !a[2].s.len) EK_SCRIPT_FAIL(ps, "drop takes x y and a path:", line);
    ek_script_item_t *it = ek_script_add(ps, frame, EK_SCRIPT_DROP);
    it->event = (ek_event_t){ .type = EK_EVENT_FILE_DROPPED, .drop = { .x = v[0], .y = v[1] } };
    it->path = a[2].s;
  } else if (sp_str_equal_cstr(cmd, "monitors_changed")) {
    if (args) EK_SCRIPT_FAIL(ps, "takes no arguments:", line);
    ek_script_event(ps, frame, (ek_event_t){ .type = EK_EVENT_MONITORS_CHANGED });
  } else if (sp_str_equal_cstr(cmd, "quit") || sp_str_equal_cstr(cmd, "focus_gained") ||
             sp_str_equal_cstr(cmd, "focus_lost") || sp_str_equal_cstr(cmd, "window_state")) {
    if (args) EK_SCRIPT_FAIL(ps, "takes no arguments:", line);
    ek_event_type_t type = sp_str_equal_cstr(cmd, "quit")           ? EK_EVENT_QUIT_REQUESTED
                           : sp_str_equal_cstr(cmd, "focus_gained") ? EK_EVENT_FOCUS_GAINED
                           : sp_str_equal_cstr(cmd, "focus_lost")   ? EK_EVENT_FOCUS_LOST
                                                                    : EK_EVENT_WINDOW_STATE_CHANGED;
    ek_script_event(ps, frame, (ek_event_t){ .type = type });
  } else if (sp_str_equal_cstr(cmd, "resize")) {
    u32 w = 0, h = 0;
    if (args != 2 || !ek_script_u32(a[0].s, &w) || !ek_script_u32(a[1].s, &h)) {
      EK_SCRIPT_FAIL(ps, "resize takes a width and a height:", line);
    }
    ek_script_event(ps, frame, (ek_event_t){ .type = EK_EVENT_WINDOW_RESIZED, .resize = { w, h } });
  } else if (sp_str_equal_cstr(cmd, "scale")) {
    if (args != 1 || !ek_script_floats(ps, a, 0, 1, v)) EK_SCRIPT_FAIL(ps, "scale takes a number:", line);
    ek_script_event(ps, frame, (ek_event_t){ .type = EK_EVENT_WINDOW_SCALE_CHANGED, .scale.scale = v[0] });
  } else if (sp_str_equal_cstr(cmd, "key_down") || sp_str_equal_cstr(cmd, "key_up") || sp_str_equal_cstr(cmd, "key")) {
    ek_key_t key = EK_KEY_UNKNOWN;
    if (!args || !ek_script_key(a[0].s, &key)) EK_SCRIPT_FAIL(ps, "unknown key in", line);
    bool repeat = false;
    u32 mods = 0;
    bool down = sp_str_equal_cstr(cmd, "key_down");
    if (!ek_script_options(ps, a, 1, args, down ? &repeat : NULL, &mods)) return;
    ek_event_t ev = { .type = sp_str_equal_cstr(cmd, "key_up") ? EK_EVENT_KEY_UP : EK_EVENT_KEY_DOWN,
                      .key = { .key = key, .mods = mods, .repeat = repeat } };
    ek_script_event(ps, frame, ev);
    if (sp_str_equal_cstr(cmd, "key")) {
      ev.type = EK_EVENT_KEY_UP;
      ek_script_event(ps, frame + 1, ev);
    }
  } else if (sp_str_equal_cstr(cmd, "text")) {
    if (args != 1 || !a[0].quoted) EK_SCRIPT_FAIL(ps, "text takes one quoted string:", line);
    ek_script_text(ps, frame, a[0]);
  } else if (sp_str_equal_cstr(cmd, "mouse_move")) {
    if ((args != 2 && args != 4) || !ek_script_floats(ps, a, 0, args, v)) {
      EK_SCRIPT_FAIL(ps, "mouse_move takes x y [dx dy]:", line);
    }
    if (args == 2) {
      v[2] = v[0] - ps->mouse_x;
      v[3] = v[1] - ps->mouse_y;
    }
    ps->mouse_x = v[0];
    ps->mouse_y = v[1];
    ek_script_event(ps, frame, (ek_event_t){ .type = EK_EVENT_MOUSE_MOVED, .mouse = { v[0], v[1], v[2], v[3], 0, 0 } });
  } else if (sp_str_equal_cstr(cmd, "mouse_down") || sp_str_equal_cstr(cmd, "mouse_up") ||
             sp_str_equal_cstr(cmd, "click")) {
    ek_mouse_button_t button = EK_MOUSE_LEFT;
    if (!args || !ek_script_button(a[0].s, &button)) EK_SCRIPT_FAIL(ps, "unknown mouse button in", line);
    u32 next = 1;
    if (args >= 3 && ek_script_is_number(a[1])) {
      if (!ek_script_floats(ps, a, 1, 2, v)) return;
      ps->mouse_x = v[0];
      ps->mouse_y = v[1];
      next = 3;
    }
    u32 mods = 0;
    if (!ek_script_options(ps, a, next, args, NULL, &mods)) return;
    ek_event_t ev = { .type = sp_str_equal_cstr(cmd, "mouse_up") ? EK_EVENT_MOUSE_UP : EK_EVENT_MOUSE_DOWN,
                      .mouse = { .x = ps->mouse_x, .y = ps->mouse_y, .button = button, .mods = mods } };
    ek_script_event(ps, frame, ev);
    if (sp_str_equal_cstr(cmd, "click")) {
      ev.type = EK_EVENT_MOUSE_UP;
      ek_script_event(ps, frame + 1, ev);
    }
  } else if (sp_str_equal_cstr(cmd, "wheel") || sp_str_equal_cstr(cmd, "mouse_enter") ||
             sp_str_equal_cstr(cmd, "mouse_leave")) {
    if (args != 2 || !ek_script_floats(ps, a, 0, 2, v)) EK_SCRIPT_FAIL(ps, "takes x y:", line);
    if (sp_str_equal_cstr(cmd, "wheel")) {
      ek_script_event(ps, frame, (ek_event_t){ .type = EK_EVENT_MOUSE_WHEEL, .wheel = { v[0], v[1] } });
    } else {
      ps->mouse_x = v[0];
      ps->mouse_y = v[1];
      ek_event_type_t type = sp_str_equal_cstr(cmd, "mouse_enter") ? EK_EVENT_MOUSE_ENTERED : EK_EVENT_MOUSE_LEFT;
      ek_script_event(ps, frame, (ek_event_t){ .type = type, .mouse = { .x = v[0], .y = v[1] } });
    }
  } else if (sp_str_equal_cstr(cmd, "pad_connect")) {
    u32 slot = 0, caps = 0;
    ek_pad_kind_t kind = EK_PAD_KIND_UNKNOWN;
    if (args < 2 || !ek_script_pad_slot(a[0].s, &slot) || !ek_script_pad_kind(a[1].s, &kind)) {
      EK_SCRIPT_FAIL(ps, "pad_connect takes a slot (0-7) and a kind:", line);
    }
    if (args == 4 && ek_script_is(a[2], "caps")) {
      if (!ek_script_parse_pad_caps(a[3].s, &caps)) EK_SCRIPT_FAIL(ps, "unknown pad caps in", line);
    } else if (args != 2) {
      EK_SCRIPT_FAIL(ps, "pad_connect takes slot kind [caps c]:", line);
    }
    ek_script_event(ps, frame, (ek_event_t){ .type = EK_EVENT_PAD_CONNECTED,
                                             .pad = { .slot = slot, .kind = kind, .caps = caps } });
  } else if (sp_str_equal_cstr(cmd, "pad_disconnect")) {
    u32 slot = 0;
    if (args != 1 || !ek_script_pad_slot(a[0].s, &slot)) EK_SCRIPT_FAIL(ps, "pad_disconnect takes a slot (0-7):", line);
    ek_script_event(ps, frame, (ek_event_t){ .type = EK_EVENT_PAD_DISCONNECTED, .pad = { .slot = slot } });
  } else if (sp_str_equal_cstr(cmd, "pad_down") || sp_str_equal_cstr(cmd, "pad_up") ||
             sp_str_equal_cstr(cmd, "pad_press")) {
    u32 slot = 0;
    ek_pad_button_t button = EK_PAD_SOUTH;
    if (args != 2 || !ek_script_pad_slot(a[0].s, &slot) || !ek_script_pad_button(a[1].s, &button)) {
      EK_SCRIPT_FAIL(ps, "takes a slot (0-7) and a pad button:", line);
    }
    ek_event_t ev = { .type = sp_str_equal_cstr(cmd, "pad_up") ? EK_EVENT_PAD_UP : EK_EVENT_PAD_DOWN,
                      .pad = { .slot = slot, .index = (u32)button } };
    ek_script_event(ps, frame, ev);
    if (sp_str_equal_cstr(cmd, "pad_press")) {
      ev.type = EK_EVENT_PAD_UP;
      ek_script_event(ps, frame + 1, ev);
    }
  } else if (sp_str_equal_cstr(cmd, "pad_axis")) {
    u32 slot = 0;
    ek_pad_axis_t axis = EK_PAD_AXIS_LEFT_X;
    if (args != 3 || !ek_script_pad_slot(a[0].s, &slot) || !ek_script_pad_axis(a[1].s, &axis) ||
        !ek_script_floats(ps, a, 2, 1, v)) {
      EK_SCRIPT_FAIL(ps, "pad_axis takes a slot (0-7), an axis and a value:", line);
    }
    ek_script_event(ps, frame, (ek_event_t){ .type = EK_EVENT_PAD_AXIS,
                                             .pad = { .slot = slot, .index = (u32)axis, .value = v[0] } });
  } else {
    ek_script_fail(ps, "unknown command", cmd);
  }
}

static void ek_script_pass(ek_script_parser_t *ps, sp_str_t text) {
  u64 start = 0;
  ps->line = 0;
  for (u64 i = 0; i <= text.len && !ps->failed; i++) {
    if (i < text.len && text.data[i] != '\n') continue;
    ps->line++;
    ek_script_line(ps, (sp_str_t){ .data = text.data + start, .len = (u32)(i - start) });
    start = i + 1;
  }
}

// Stable bottom-up merge sort by frame.
static void ek_script_sort(ek_script_item_t *items, u64 n, ek_script_item_t *tmp) {
  ek_script_item_t *src = items, *dst = tmp;
  for (u64 width = 1; width < n; width *= 2) {
    for (u64 lo = 0; lo < n; lo += 2 * width) {
      u64 mid = EK_MIN(lo + width, n), hi = EK_MIN(lo + 2 * width, n);
      u64 i = lo, j = mid, k = lo;
      while (i < mid && j < hi) dst[k++] = src[j].frame < src[i].frame ? src[j++] : src[i++];
      while (i < mid) dst[k++] = src[i++];
      while (j < hi) dst[k++] = src[j++];
    }
    ek_script_item_t *t = src;
    src = dst;
    dst = t;
  }
  if (src != items) EK_MEM_COPY(items, src, n * sizeof(*items));
}

ek_err_t ek_script_parse(ek_arena_t *arena, ek_arena_t *scratch, sp_str_t text, ek_script_t *out,
                         ek_script_error_t *error) {
  *out = (ek_script_t){0};
  if (error) *error = (ek_script_error_t){0};
  ek_script_parser_t ps = { .error = error };
  ek_script_pass(&ps, text);
  if (ps.failed) return EK_ERR_INVALID_DATA;

  u64 count = ps.count;
  ek_script_item_t *items = EK_PUSH_ARRAY(arena, ek_script_item_t, EK_MAX(count, 1u));
  ps = (ek_script_parser_t){ .items = items, .error = error };
  ek_script_pass(&ps, text);
  EK_ASSERT(!ps.failed && ps.count == count);

  bool sorted = true;
  for (u64 i = 1; i < count && sorted; i++) sorted = items[i - 1].frame <= items[i].frame;
  if (!sorted) {
    ek_temp_t t = ek_temp_begin(scratch);
    ek_script_sort(items, count, EK_PUSH_ARRAY(scratch, ek_script_item_t, count));
    ek_temp_end(t);
  }
  *out = (ek_script_t){ .items = items, .count = count };
  return EK_OK;
}
