// Shared by every platform backend.

static const c8 *const ek_key_names[EK_KEY_COUNT] = {
#define EK_KEY_NAME(name) #name,
  EK_KEYS(EK_KEY_NAME)
#undef EK_KEY_NAME
};

static const c8 *const ek_cursor_names[EK_CURSOR_COUNT] = {
#define EK_CURSOR_NAME(name) #name,
  EK_CURSORS(EK_CURSOR_NAME)
#undef EK_CURSOR_NAME
};

const c8 *ek_key_name(ek_key_t key) {
  return (u32)key < EK_KEY_COUNT ? ek_key_names[key] : "INVALID";
}

const c8 *ek_cursor_name(ek_cursor_t cursor) {
  return (u32)cursor < EK_CURSOR_COUNT ? ek_cursor_names[cursor] : "INVALID";
}

u32 ek_window_unsupported(const ek_window_desc_t *desc, u32 caps) {
  u32 asked = 0;
  if (desc->centered || desc->positioned) asked |= EK_WINDOW_CAP_POSITION;
  if (desc->undecorated) asked |= EK_WINDOW_CAP_UNDECORATED;
  if (desc->transparent) asked |= EK_WINDOW_CAP_TRANSPARENT;
  if (desc->always_on_top) asked |= EK_WINDOW_CAP_ALWAYS_ON_TOP;
  if (desc->hidden) asked |= EK_WINDOW_CAP_HIDDEN;
  return asked & ~caps;
}

void ek_window_warn_unsupported(const c8 *window_system, const ek_window_desc_t *desc, u32 caps) {
  u32 missing = ek_window_unsupported(desc, caps);
  if (missing & EK_WINDOW_CAP_POSITION) {
    EK_LOG(EK_LOG_WARN, "platform", "{} can't place windows: ignoring {}", sp_fmt_cstr(window_system),
           sp_fmt_cstr(desc->centered ? "centered" : "positioned"));
  }
  if (missing & EK_WINDOW_CAP_UNDECORATED) {
    EK_LOG(EK_LOG_WARN, "platform", "{} can't remove window decorations: ignoring undecorated", sp_fmt_cstr(window_system));
  }
  if (missing & EK_WINDOW_CAP_TRANSPARENT) {
    EK_LOG(EK_LOG_WARN, "platform", "{} can't make windows transparent: the window is opaque", sp_fmt_cstr(window_system));
  }
  if (missing & EK_WINDOW_CAP_HIDDEN) {
    EK_LOG(EK_LOG_WARN, "platform", "{} can't hide its window: it is shown", sp_fmt_cstr(window_system));
  }
  if (missing & EK_WINDOW_CAP_ALWAYS_ON_TOP) {
    EK_LOG(EK_LOG_WARN, "platform", "{} can't keep windows on top: ignoring always_on_top", sp_fmt_cstr(window_system));
  }
}

bool ek_window_fit_work_area(u32 *width, u32 *height, u32 work_width, u32 work_height) {
  if (!work_width || !work_height || !*width || !*height) return false;
  f32 fit = EK_MIN(0.9f * (f32)work_width / (f32)*width, 0.9f * (f32)work_height / (f32)*height);
  if (fit >= 1.0f) return false;
  *width = EK_MAX((u32)((f32)*width * fit), 1u);
  *height = EK_MAX((u32)((f32)*height * fit), 1u);
  return true;
}

// For backends: a key's label from the character it types (0: none), as
// ek_platform_key_label promises: upper-cased (ASCII and Latin-1; other
// scripts as they come), else the key's name.
sp_str_t ek_platform_key_label_from(ek_key_t key, u32 codepoint, ek_arena_t *arena) {
  if (codepoint <= 0x20u || (codepoint >= 0x7Fu && codepoint <= 0xA0u) || codepoint > 0x10FFFFu ||
      (codepoint >= 0xD800u && codepoint < 0xE000u)) {
    return sp_cstr_as_str(ek_key_name(key));
  }
  if ((codepoint >= 'a' && codepoint <= 'z') || (codepoint >= 0xE0u && codepoint <= 0xFEu && codepoint != 0xF7u)) {
    codepoint -= 0x20u;
  }
  c8 *out = ek_arena_push(arena, 4, 1);
  u32 n;
  if (codepoint < 0x80u) {
    out[0] = (c8)codepoint;
    n = 1;
  } else if (codepoint < 0x800u) {
    out[0] = (c8)(0xC0u | codepoint >> 6);
    out[1] = (c8)(0x80u | (codepoint & 0x3Fu));
    n = 2;
  } else if (codepoint < 0x10000u) {
    out[0] = (c8)(0xE0u | codepoint >> 12);
    out[1] = (c8)(0x80u | ((codepoint >> 6) & 0x3Fu));
    out[2] = (c8)(0x80u | (codepoint & 0x3Fu));
    n = 3;
  } else {
    out[0] = (c8)(0xF0u | codepoint >> 18);
    out[1] = (c8)(0x80u | ((codepoint >> 12) & 0x3Fu));
    out[2] = (c8)(0x80u | ((codepoint >> 6) & 0x3Fu));
    out[3] = (c8)(0x80u | (codepoint & 0x3Fu));
    n = 4;
  }
  return (sp_str_t){ .data = out, .len = n };
}

// Only http, https and mailto, with nothing a shell or a terminal would
// read specially (backends never go through a shell; this is belt and braces).
bool ek_platform_url_allowed(sp_str_t url) {
  if (!url.len || url.len > 4096u) return false;
  bool scheme = sp_str_starts_with(url, sp_str_lit("https://")) || sp_str_starts_with(url, sp_str_lit("http://")) ||
                sp_str_starts_with(url, sp_str_lit("mailto:"));
  if (!scheme) return false;
  for (u32 i = 0; i < url.len; i++) {
    u8 c = (u8)url.data[i];
    if (c < 0x21u || c == 0x7Fu) return false; // controls and spaces: percent-encode them
  }
  return true;
}

u32 ek_event_push_string(ek_event_queue_t *queue, sp_str_t s) {
  if (queue->string_count == EK_EVENT_STRINGS || s.len > EK_EVENT_STRING_BYTES - queue->string_used) {
    queue->dropped++;
    return UINT32_MAX;
  }
  c8 *at = queue->string_bytes + queue->string_used;
  if (s.len) EK_MEM_COPY(at, s.data, s.len);
  queue->string_used += s.len;
  queue->strings[queue->string_count] = (sp_str_t){ .data = at, .len = s.len };
  return queue->string_count++;
}

void ek_event_queue_clear(ek_event_queue_t *queue) {
  queue->count = 0;
  queue->dropped = 0;
  queue->string_count = 0;
  queue->string_used = 0;
}

ek_events_t ek_event_queue_events(const ek_event_queue_t *queue) {
  return (ek_events_t){ .items = queue->items, .count = queue->count, .strings = queue->strings,
                        .string_count = queue->string_count };
}

void ek_event_push(ek_event_queue_t *queue, ek_event_t event) {
  if (queue->count > 0) {
    ek_event_t *last = &queue->items[queue->count - 1];
    if (event.type == EK_EVENT_MOUSE_MOVED && last->type == EK_EVENT_MOUSE_MOVED) {
      last->mouse.x = event.mouse.x;
      last->mouse.y = event.mouse.y;
      last->mouse.dx += event.mouse.dx;
      last->mouse.dy += event.mouse.dy;
      return;
    }
    if (event.type == EK_EVENT_MOUSE_WHEEL && last->type == EK_EVENT_MOUSE_WHEEL) {
      last->wheel.x += event.wheel.x;
      last->wheel.y += event.wheel.y;
      return;
    }
  }
  if (queue->count == EK_EVENT_CAPACITY) {
    queue->dropped++;
    return;
  }
  queue->items[queue->count++] = event;
}

#if !defined(EK_PLATFORM_WEB)
bool ek_platform_capture_start(ek_platform_t *p, sp_str_t name, bool with_audio, u32 quality) {
  (void)p; (void)name; (void)with_audio; (void)quality;
  return false;
}
void ek_platform_capture_stop(ek_platform_t *p) { (void)p; }
#endif
