// The UI's layout (ek_ui_core.c's boxes into rects), and from it the draw
// list, the hit list and the navigation stops. Pure. Unity fragment after
// ek_ui_core.c.
//
// A box is ~470 bytes and a layout visits each a dozen times, so the passes
// run over nodes instead: what the layout reads of a box, packed, in build
// order (parents before children, so walking forwards is top down and walking
// backwards bottom up, with no recursion). Five passes:
//   prepare   nodes from boxes; texts measured on one line
//   fit x     backwards: what each box would like, and the least it can take
//   flow x    forwards: sizes for the children; texts wrap at their width
//   fit y     backwards
//   flow y    forwards: sizes and positions for the children, whole-pixel rects
// Floating boxes take part where they were built: after what they float on.
// Axis 0 is x, 1 is y.

#define EK_UI_NODE_TEXT 1u
#define EK_UI_NODE_FLOATS 2u
#define EK_UI_NODE_CLIPS 4u
#define EK_UI_NODE_SCROLL_X 8u // SCROLL_X << axis
#define EK_UI_NODE_SCROLL_Y 16u
#define EK_UI_NODE_SLIDES 32u  // EK_UI_ANIMATE_*
#define EK_UI_NODE_ORPHAN 64u  // built into the sink: never laid out

static ek_vec2_t ek_ui_measure_hashed(ek_ui_t *ui, u64 h, sp_str_t text, ek_font_t font, f32 size, f32 wrap) {
  if (!ui->host.measure || !text.len) {
    f32 lh = ui->host.line_height ? ui->host.line_height(ui->host.user, font, size) : size * 1.3f;
    return (ek_vec2_t){ 0.0f, lh };
  }
  u64 slot_key = h ^ ((u64)font.v * 0x9E3779B97F4A7C15ull);
  u32 slot = (u32)((slot_key ^ (u64)(u32)(size * 64.0f) ^ ((u64)(u32)(wrap * 4.0f) << 20)) & (EK_UI_MEASURE_SLOTS - 1u));
  ek_ui_measure_entry_t *m = &ui->measures[slot];
  if (m->frame && m->hash == h && m->font == font.v && m->size == size && m->wrap == wrap) {
    m->frame = ui->frame_index;
    return m->result;
  }
  ek_vec2_t r = ui->host.measure(ui->host.user, text, font, size, wrap);
  *m = (ek_ui_measure_entry_t){ .hash = h, .font = font.v, .size = size, .wrap = wrap, .result = r, .frame = ui->frame_index };
  return r;
}

static ek_vec2_t ek_ui_measure(ek_ui_t *ui, sp_str_t text, ek_font_t font, f32 size, f32 wrap) {
  return ek_ui_measure_hashed(ui, ek_ui_hash(0, text), text, font, size, wrap);
}

// A text box's size, wrapped at wrap (0: one line, kept from the fit pass).
static ek_vec2_t ek_ui_measure_box(ek_ui_t *ui, const ek_ui_box_t *b, f32 wrap) {
  return ek_ui_measure_hashed(ui, b->text_hash, b->text, b->text_style.font, b->text_style.size, wrap);
}

static f32 ek_ui_line_height(ek_ui_t *ui, ek_font_t font, f32 size) {
  return ui->host.line_height ? ui->host.line_height(ui->host.user, font, size) : size * 1.3f;
}

static f32 ek_ui_clamp_size(const ek_ui_node_t *k, u32 axis, f32 v) {
  v = EK_MAX(v, k->lo[axis]);
  if (k->hi[axis] > 0.0f) v = EK_MIN(v, k->hi[axis]);
  return EK_MAX(v, 0.0f);
}

static bool ek_ui_floating(const ek_ui_box_t *b) {
  return b->desc.floating.kind != EK_UI_FLOAT_NONE;
}

// The box that scrolls this one up and down; 0: none.
static ek_ui_key_t ek_ui_list_of(ek_ui_t *ui, const ek_ui_box_t *b) {
  while (!ek_ui_floating(b) && b->parent) {
    b = ek_ui_at(ui, b->parent);
    if (b->desc.scroll_y) return b->key;
  }
  return (ek_ui_key_t){0};
}

// The boxes come in build order, which isn't their order in memory: ask for
// one a few steps ahead.
static void ek_ui_ahead(const ek_ui_t *ui, u32 n) {
  if (n + 8u >= ui->built_count) return;
  const c8 *b = (const c8 *)&ui->boxes[ui->built[n + 8u]];
  EK_PREFETCH(b);
  EK_PREFETCH(b + 64);
  EK_PREFETCH(b + 128);
  EK_PREFETCH(b + 192);
}

static u32 ek_ui_prepare(ek_ui_t *ui) {
  ek_ui_node_t *nodes = ui->nodes;
  ui->same_count = 0;
  ui->float_count = 0;
  for (u32 n = 0; n < ui->built_count; n++) {
    ek_ui_ahead(ui, n);
    ek_ui_box_t *b = ek_ui_at(ui, ui->built[n]);
    const ek_ui_box_desc_t *d = &b->desc;
    ek_ui_node_t *k = &nodes[n];
    k->first = k->last = k->next = 0;
    k->value[0] = d->width.value;
    k->value[1] = d->height.value;
    k->lo[0] = d->width.min;
    k->lo[1] = d->height.min;
    k->hi[0] = d->width.max;
    k->hi[1] = d->height.max;
    k->pad[0] = d->padding.left + d->padding.right;
    k->pad[1] = d->padding.top + d->padding.bottom;
    k->pad0[0] = d->padding.left;
    k->pad0[1] = d->padding.top;
    k->gap = d->gap;
    k->kind[0] = (u8)d->width.kind;
    k->kind[1] = (u8)d->height.kind;
    k->along = (u8)d->direction;
    k->align[0] = (u8)d->align_x;
    k->align[1] = (u8)d->align_y;
    k->count = k->growers = 0;
    u32 bits = (b->is_text ? EK_UI_NODE_TEXT : 0u) | (d->clip ? EK_UI_NODE_CLIPS : 0u) | (d->scroll_x ? EK_UI_NODE_SCROLL_X : 0u) |
               (d->scroll_y ? EK_UI_NODE_SCROLL_Y : 0u) | (ek_ui_floating(b) ? EK_UI_NODE_FLOATS : 0u) |
               ((d->flags & (EK_UI_ANIMATE_X | EK_UI_ANIMATE_Y)) ? EK_UI_NODE_SLIDES : 0u);
    k->parent = 0;
    if (n) {
      if (!b->parent) {
        bits |= EK_UI_NODE_ORPHAN;
        k->size[0] = k->size[1] = 0.0f;
      } else {
        k->parent = b->parent == ui->root ? 0u : ek_ui_at(ui, b->parent)->order + 1u;
        if (!(bits & EK_UI_NODE_FLOATS)) {
          ek_ui_node_t *p = &nodes[k->parent];
          if (p->last) nodes[p->last].next = n;
          else p->first = n;
          p->last = n;
          p->count++;
          p->growers = (u16)(p->growers + (k->kind[p->along] == EK_UI_SIZE_GROW));
        }
      }
    }
    k->bits = (u8)bits;
    if ((bits & (EK_UI_NODE_FLOATS | EK_UI_NODE_ORPHAN)) == EK_UI_NODE_FLOATS) ui->floats[ui->float_count++] = n;
    if (!b->is_text) continue;
    b->text_line = ek_ui_measure_box(ui, b, 0.0f);
    if (!d->same_width) continue;
    // Label columns: each same_width group's widest text (padding included).
    u32 g = 0;
    while (g < ui->same_count && ui->same_id[g] != d->same_width) g++;
    if (g == ui->same_count) {
      if (g == EK_UI_SAME_GROUPS) continue;
      ui->same_id[ui->same_count] = d->same_width;
      ui->same_w[ui->same_count++] = 0.0f;
    }
    ui->same_w[g] = EK_MAX(ui->same_w[g], b->text_line.x + k->pad[0]);
  }
  return ui->built_count;
}

// Bottom up: what each box would like (pref) and the least it can take (min).
static void ek_ui_fit(ek_ui_t *ui, u32 count, u32 axis) {
  ek_ui_node_t *nodes = ui->nodes;
  for (u32 n = count; n-- > 0;) {
    ek_ui_node_t *k = &nodes[n];
    f32 pref = 0.0f, min = 0.0f;
    if (k->kind[axis] == EK_UI_SIZE_FIXED) {
      pref = min = k->value[axis];
    } else if (k->kind[axis] == EK_UI_SIZE_PERCENT) { // the parent decides
    } else if (k->bits & EK_UI_NODE_TEXT) {
      if (axis == 0) {
        // The least: its longest word (wrapped at 1 pixel), unless it can't wrap.
        const ek_ui_box_t *b = ek_ui_at(ui, ui->built[n]);
        pref = b->text_line.x;
        min = (b->desc.flags & EK_UI_ELLIPSIS) ? 0.0f
            : (b->desc.flags & EK_UI_NO_WRAP) || !b->text_breaks ? pref : ek_ui_measure_box(ui, b, 1.0f).x;
        pref += k->pad[0];
        min += k->pad[0];
        for (u32 g = 0; b->desc.same_width && g < ui->same_count; g++) {
          if (ui->same_id[g] == b->desc.same_width) pref = min = ui->same_w[g];
        }
      } else {
        pref = min = k->text_h + k->pad[1];
      }
    } else {
      f32 sum = 0.0f, sum_min = 0.0f, most = 0.0f, most_min = 0.0f;
      for (u32 c = k->first; c; c = nodes[c].next) {
        f32 p = nodes[c].pref[axis], m = nodes[c].min[axis];
        sum += p;
        sum_min += m;
        most = EK_MAX(most, p);
        most_min = EK_MAX(most_min, m);
      }
      bool along = k->along == axis;
      f32 gaps = k->count > 1 ? k->gap * (f32)(k->count - 1) : 0.0f;
      pref = (along ? sum + gaps : most) + k->pad[axis];
      min = (along ? sum_min + gaps : most_min) + k->pad[axis];
      // Scrolling boxes don't grow with what they scroll, and clipping boxes
      // (panels, windows' content) may get smaller than what's in them: it is
      // cut at their edge, never pushed out over their neighbours.
      if (k->bits & (EK_UI_NODE_CLIPS | (EK_UI_NODE_SCROLL_X << axis))) min = k->pad[axis];
    }
    k->pref[axis] = ek_ui_clamp_size(k, axis, pref);
    k->min[axis] = EK_MIN(ek_ui_clamp_size(k, axis, min), k->pref[axis]);
  }
}

static bool ek_ui_can_change(const ek_ui_node_t *k, u32 axis, bool grow) {
  return grow ? k->kind[axis] == EK_UI_SIZE_GROW && (k->hi[axis] <= 0.0f || k->size[axis] < k->hi[axis] - 0.01f)
              : k->kind[axis] != EK_UI_SIZE_FIXED && k->size[axis] > k->min[axis] + 0.01f;
}

// Sizes for b's children along axis, from b's own size.
static void ek_ui_distribute(ek_ui_node_t *nodes, const ek_ui_node_t *b, u32 axis) {
  f32 content = EK_MAX(b->size[axis] - b->pad[axis], 0.0f);
  bool scrolls = (b->bits & (EK_UI_NODE_SCROLL_X << axis)) != 0;
  if (b->along != axis) {
    for (u32 c = b->first; c;) {
      ek_ui_node_t *k = &nodes[c];
      c = k->next;
      switch (k->kind[axis]) {
        case EK_UI_SIZE_GROW: k->size[axis] = ek_ui_clamp_size(k, axis, content); break;
        case EK_UI_SIZE_PERCENT: k->size[axis] = ek_ui_clamp_size(k, axis, content * k->value[axis]); break;
        case EK_UI_SIZE_FIXED: k->size[axis] = k->pref[axis]; break;
        case EK_UI_SIZE_FIT:
        default: k->size[axis] = scrolls ? k->pref[axis] : EK_MAX(EK_MIN(k->pref[axis], content), k->min[axis]); break;
      }
    }
    return;
  }
  f32 used = 0.0f;
  for (u32 c = b->first; c;) {
    ek_ui_node_t *k = &nodes[c];
    c = k->next;
    k->size[axis] = k->kind[axis] == EK_UI_SIZE_PERCENT ? ek_ui_clamp_size(k, axis, content * k->value[axis]) : k->pref[axis];
    used += k->size[axis];
  }
  used += b->count > 1 ? b->gap * (f32)(b->count - 1) : 0.0f;
  f32 left = content - used;
  // Growing: the smallest growers first, until they are even,
  // never past a max. Shrinking: the largest shrinkable first, never below a
  // min. A scrolling box never squeezes its children.
  for (u32 round = 0; round < 32 && ek_absf(left) > 0.01f; round++) {
    bool grow = left > 0.0f;
    if (grow ? !b->growers : scrolls) break;
    f32 first = grow ? 1e30f : -1e30f, second = first;
    u32 n = 0;
    for (u32 c = b->first; c; c = nodes[c].next) {
      const ek_ui_node_t *k = &nodes[c];
      if (!ek_ui_can_change(k, axis, grow)) continue;
      f32 v = k->size[axis];
      if (grow ? v < first : v > first) {
        second = first;
        first = v;
      } else if (grow ? (v > first && v < second) : (v < first && v > second)) {
        second = v;
      }
    }
    for (u32 c = b->first; c; c = nodes[c].next) {
      n += ek_ui_can_change(&nodes[c], axis, grow) && ek_absf(nodes[c].size[axis] - first) < 0.01f;
    }
    if (!n) break;
    // Move the extreme ones toward the next size (or by an even share of what's left).
    f32 step = left / (f32)n;
    if (second < 1e29f && second > -1e29f) step = grow ? EK_MIN(step, second - first) : EK_MAX(step, second - first);
    for (u32 c = b->first; c; c = nodes[c].next) {
      ek_ui_node_t *k = &nodes[c];
      if (!ek_ui_can_change(k, axis, grow) || ek_absf(k->size[axis] - first) >= 0.01f) continue;
      f32 before = k->size[axis];
      f32 v = before + step;
      v = grow ? (k->hi[axis] > 0.0f ? EK_MIN(v, k->hi[axis]) : v) : EK_MAX(v, k->min[axis]);
      k->size[axis] = v;
      left -= v - before;
    }
  }
}

// What a floating box is placed against: its parent, or the screen (the root).
static const ek_ui_node_t *ek_ui_target(const ek_ui_t *ui, u32 n) {
  return &ui->nodes[ui->boxes[ui->built[n]].desc.floating.kind == EK_UI_FLOAT_SCREEN ? 0u : ui->nodes[n].parent];
}

// A floating box's size along axis: its own (grow is fit), or a share of its target's.
static void ek_ui_float_size(ek_ui_t *ui, u32 n, u32 axis) {
  ek_ui_node_t *k = &ui->nodes[n];
  k->size[axis] = k->kind[axis] == EK_UI_SIZE_PERCENT ? ek_ui_clamp_size(k, axis, ek_ui_target(ui, n)->size[axis] * k->value[axis]) : k->pref[axis];
}

// A one-line text cut to fit width pixels: the longest start of it (whole
// characters, trailing spaces dropped) that fits with "…" after it, found by
// a binary search measured through the host. Nothing fits: no text.
static void ek_ui_ellipsize(ek_ui_t *ui, ek_ui_box_t *b, f32 width) {
  if (b->text_line.x <= width + 0.5f) return;
  const c8 *t = b->text.data;
  c8 buf[512];
  u32 len = EK_MIN(b->text.len, (u32)sizeof(buf) - 4u);
  while (len > 0 && len < b->text.len && ((u8)t[len] & 0xC0u) == 0x80u) len--; // a long text: cut between characters
  u32 lo = 0, hi = len + 1u; // a start of lo bytes fits (0 always counts); hi doesn't
  ek_vec2_t lo_size = { 0, b->text_line.y };
  u32 lo_n = 0;
  while (hi - lo > 1u) {
    u32 mid = (lo + hi) / 2u;
    while (mid > lo && mid < len && ((u8)t[mid] & 0xC0u) == 0x80u) mid--;
    if (mid == lo) {
      mid = (lo + hi) / 2u + 1u;
      while (mid < hi && mid < len && ((u8)t[mid] & 0xC0u) == 0x80u) mid++;
      if (mid >= hi) break;
    }
    u32 n = mid;
    while (n > 0 && t[n - 1u] == ' ') n--;
    EK_MEM_COPY(buf, t, n);
    EK_MEM_COPY(buf + n, "\xE2\x80\xA6", 3);
    ek_vec2_t sz = ek_ui_measure(ui, (sp_str_t){ buf, n + 3u }, b->text_style.font, b->text_style.size, 0.0f);
    if (sz.x <= width + 0.5f) {
      lo = mid;
      lo_n = n;
      lo_size = sz;
    } else {
      hi = mid;
    }
  }
  if (!lo) {
    b->text = (sp_str_t){0};
    b->text_line = (ek_vec2_t){ 0, b->text_line.y };
    return;
  }
  EK_MEM_COPY(buf, t, lo_n);
  EK_MEM_COPY(buf + lo_n, "\xE2\x80\xA6", 3);
  ek_ui_box_set_text(ui, b, (sp_str_t){ buf, lo_n + 3u });
  b->text_line = lo_size;
}

// Top down: widths. A text wraps at its final width (or is cut with "…").
static void ek_ui_flow_x(ek_ui_t *ui, u32 count) {
  ek_ui_node_t *nodes = ui->nodes;
  nodes[0].size[0] = ui->in.size.x;
  for (u32 n = 0; n < count; n++) {
    ek_ui_node_t *k = &nodes[n];
    if (k->bits & EK_UI_NODE_FLOATS) ek_ui_float_size(ui, n, 0);
    if (k->first) ek_ui_distribute(nodes, k, 0);
    if (!(k->bits & EK_UI_NODE_TEXT)) continue;
    ek_ui_box_t *b = ek_ui_at(ui, ui->built[n]);
    f32 room = k->size[0] - k->pad[0], w = EK_MAX(room, 1.0f);
    if (b->desc.flags & EK_UI_ELLIPSIS) ek_ui_ellipsize(ui, b, room);
    bool wrap = !(b->desc.flags & (EK_UI_NO_WRAP | EK_UI_ELLIPSIS)) && w + 0.5f < k->pref[0] - k->pad[0];
    b->wrap = wrap ? w : 0.0f;
    k->text_h = b->text_h = wrap ? ek_ui_measure_box(ui, b, b->wrap).y : b->text_line.y;
  }
}

static ek_vec2_t ek_ui_point(ek_ui_point_t p, f32 x, f32 y, f32 w, f32 h) {
  u32 i = (u32)p;
  return (ek_vec2_t){ x + w * 0.5f * (f32)(i % 3u), y + h * 0.5f * (f32)(i / 3u) };
}

// A box that slides: drawn on its way to its place (from it, the first frame).
static void ek_ui_place_animated(ek_ui_t *ui, ek_ui_box_t *b, ek_ui_node_t *k) {
  for (u32 a = 0; a < 2; a++) {
    if (!(b->desc.flags & (a ? EK_UI_ANIMATE_Y : EK_UI_ANIMATE_X)) || b->frames <= 1) {
      b->anim_at[a] = k->at[a];
      continue;
    }
    b->anim_at[a] += (k->at[a] - b->anim_at[a]) * ui->rate;
    if (ek_absf(b->anim_at[a] - k->at[a]) < 1.0f) b->anim_at[a] = k->at[a];
    else ui->animating = true;
    k->at[a] = b->anim_at[a];
  }
}

// Scrolling: the offset eases toward its target, kept inside the overflow.
static void ek_ui_scroll_step(ek_ui_t *ui, ek_ui_box_t *b, f32 over_x, f32 over_y) {
  b->scroll_target.x = b->desc.scroll_x ? EK_CLAMP(b->scroll_target.x, 0.0f, over_x) : 0.0f;
  b->scroll_target.y = b->desc.scroll_y ? EK_CLAMP(b->scroll_target.y, 0.0f, over_y) : 0.0f;
  b->scroll.x += (b->scroll_target.x - b->scroll.x) * ui->ease;
  b->scroll.y += (b->scroll_target.y - b->scroll.y) * ui->ease;
  if (ek_absf(b->scroll.x - b->scroll_target.x) < 0.25f) b->scroll.x = b->scroll_target.x;
  else ui->animating = true;
  if (ek_absf(b->scroll.y - b->scroll_target.y) < 0.25f) b->scroll.y = b->scroll_target.y;
  else ui->animating = true;
}

// Positions for b's children (its own is set).
static void ek_ui_place(ek_ui_t *ui, ek_ui_box_t *box, const ek_ui_node_t *b) {
  bool moves = (b->bits & (EK_UI_NODE_SCROLL_X | EK_UI_NODE_SCROLL_Y)) || box->scroll.x != 0.0f || box->scroll.y != 0.0f ||
               box->scroll_target.x != 0.0f || box->scroll_target.y != 0.0f;
  if (!b->first && !moves) {
    box->content = (ek_vec2_t){ b->pad[0], b->pad[1] };
    return;
  }
  ek_ui_node_t *nodes = ui->nodes;
  u32 along = b->along, across = 1u - along;
  f32 room[2] = { EK_MAX(b->size[0] - b->pad[0], 0.0f), EK_MAX(b->size[1] - b->pad[1], 0.0f) };
  f32 ext[2] = { 0.0f, 0.0f };
  for (u32 c = b->first; c; c = nodes[c].next) {
    ext[along] += nodes[c].size[along];
    ext[across] = EK_MAX(ext[across], nodes[c].size[across]);
  }
  ext[along] += b->count > 1 ? b->gap * (f32)(b->count - 1) : 0.0f;
  box->content = (ek_vec2_t){ ext[0] + b->pad[0], ext[1] + b->pad[1] };
  if (moves) ek_ui_scroll_step(ui, box, EK_MAX(ext[0] - room[0], 0.0f), EK_MAX(ext[1] - room[1], 0.0f));
  // Along: aligned when there is room; across: each child aligned.
  f32 free = room[along] - ext[along];
  f32 pos = free > 0.0f ? free * 0.5f * (f32)b->align[along] : 0.0f;
  f32 start[2] = { b->at[0] + b->pad0[0], b->at[1] + b->pad0[1] };
  f32 scroll[2] = { box->scroll.x, box->scroll.y };
  for (u32 c = b->first; c; c = nodes[c].next) {
    ek_ui_node_t *k = &nodes[c];
    f32 slack = room[across] - k->size[across];
    f32 off = slack > 0.0f ? slack * 0.5f * (f32)b->align[across] : 0.0f;
    k->at[along] = start[along] + pos - scroll[along];
    k->at[across] = start[across] + off - scroll[across];
    pos += k->size[along] + b->gap;
    if (k->bits & EK_UI_NODE_SLIDES) ek_ui_place_animated(ui, ek_ui_at(ui, ui->built[c]), k);
  }
}

// To whole pixels: up from a half.
static f32 ek_ui_round(f32 x) {
  x += 0.5f;
  if (!(ek_absf(x) < 8388608.0f)) return x; // whole already (or not a number)
  f32 t = (f32)(s32)x;
  return t > x ? t - 1.0f : t;
}

// Whole pixels: edges round, so neighbours share them.
static ek_rect_t ek_ui_snap(const ek_ui_node_t *k) {
  f32 x0 = ek_ui_round(k->at[0]), y0 = ek_ui_round(k->at[1]);
  f32 x1 = ek_ui_round(k->at[0] + k->size[0]), y1 = ek_ui_round(k->at[1] + k->size[1]);
  return (ek_rect_t){ x0, y0, x1 - x0, y1 - y0 };
}

// Top down: heights and positions.
static void ek_ui_flow_y(ek_ui_t *ui, u32 count) {
  ek_ui_node_t *nodes = ui->nodes;
  nodes[0].size[1] = ui->in.size.y;
  nodes[0].at[0] = nodes[0].at[1] = 0.0f;
  for (u32 n = 0; n < count; n++) {
    ek_ui_node_t *k = &nodes[n];
    if (k->bits & EK_UI_NODE_ORPHAN) {
      k->at[0] = k->at[1] = k->size[0] = k->size[1] = 0.0f;
      continue;
    }
    ek_ui_ahead(ui, n);
    ek_ui_box_t *b = ek_ui_at(ui, ui->built[n]);
    if (k->bits & EK_UI_NODE_FLOATS) {
      ek_ui_float_size(ui, n, 1);
      const ek_ui_node_t *t = ek_ui_target(ui, n);
      const ek_ui_float_t *f = &b->desc.floating;
      ek_vec2_t to = ek_ui_point(f->to, t->at[0], t->at[1], t->size[0], t->size[1]);
      ek_vec2_t self = ek_ui_point(f->self, 0.0f, 0.0f, k->size[0], k->size[1]);
      k->at[0] = to.x - self.x + f->offset.x;
      k->at[1] = to.y - self.y + f->offset.y;
    }
    if (k->first) ek_ui_distribute(nodes, k, 1);
    ek_ui_place(ui, b, k);
    b->rect = ek_ui_snap(k);
  }
}

static ek_rect_t ek_ui_intersect(ek_rect_t a, ek_rect_t b) {
  f32 x0 = EK_MAX(a.x, b.x), y0 = EK_MAX(a.y, b.y);
  f32 x1 = EK_MIN(a.x + a.width, b.x + b.width), y1 = EK_MIN(a.y + a.height, b.y + b.height);
  return (ek_rect_t){ x0, y0, EK_MAX(x1 - x0, 0.0f), EK_MAX(y1 - y0, 0.0f) };
}

// A pop-in's look for its subtree: faded and grown from 90% about its top left.
static void ek_ui_fx_enter(ek_ui_t *ui, const ek_ui_box_t *b) {
  if (!(b->desc.flags & EK_UI_POP_IN)) return;
  ui->fx_alpha = b->open_t * (1.0f - 0.45f * b->lift_t); // a dragged window: fainter, so what's under shows
  ui->fx_scale = 1.0f - 0.1f * (1.0f - b->open_t) - 0.02f * b->lift_t;
  ui->fx_pivot = (ek_vec2_t){ b->rect.x, b->rect.y };
}

static ek_rect_t ek_ui_fx_rect(const ek_ui_t *ui, ek_rect_t r) {
  if (ui->fx_scale == 1.0f) return r;
  f32 k = ui->fx_scale;
  return (ek_rect_t){ ui->fx_pivot.x + (r.x - ui->fx_pivot.x) * k, ui->fx_pivot.y + (r.y - ui->fx_pivot.y) * k, r.width * k, r.height * k };
}

// Draw items, hits and navigation stops for b and its flow children,
// pre-order; floating children wait for their turn (collected by the caller).
// Inside a clickable box, plain children don't take the mouse from it (a
// checkbox's square).
static void ek_ui_emit(ek_ui_t *ui, u32 n, const ek_rect_t *clip, bool in_clickable, ek_ui_key_t group) {
  ek_ui_ahead(ui, n);
  ek_ui_box_t *b = ek_ui_at(ui, ui->built[n]);
  u32 flags = b->desc.flags;
  f32 fx_alpha = ui->fx_alpha, fx_scale = ui->fx_scale;
  ek_vec2_t fx_pivot = ui->fx_pivot;
  if (flags & EK_UI_POP_IN) ek_ui_fx_enter(ui, b);
  if (n && ui->item_count < EK_UI_MAX_BOXES) {
    ek_ui_draw_item_t *it = &ui->items[ui->item_count++];
    it->box = b;
    it->kind = b->desc.kind;
    it->rect = b->rect;
    it->clip = *clip;
    it->desc = &b->desc;
    it->text = b->text;
    it->text_style = b->text_style;
    it->wrap = b->wrap;
    it->hot = b->hot;
    it->active = b->active;
    it->focus = b->focus;
    it->nav_focus = b->key.v && b->key.v == ui->nav.v && ui->nav_visible && (!ui->focus.v || ui->osk_open);
    it->selected = (flags & EK_UI_SELECTED) != 0;
    it->disabled = (flags & EK_UI_DISABLED) != 0;
    it->theme = &ui->themes[b->theme];
    it->scale = ui->in.scale;
    it->mouse = ui->in.mouse;
    it->alpha = ui->fx_alpha;
    if (ui->fx_scale != 1.0f) {
      it->rect = ek_ui_fx_rect(ui, it->rect);
      it->clip = ek_ui_fx_rect(ui, it->clip);
    }
  }
  if (flags & EK_UI_NAV_GROUP) group = b->key;
  u32 hit = flags | (b->desc.scroll_x ? EK_UI_HIT_SCROLL_X : 0u) | (b->desc.scroll_y ? EK_UI_HIT_SCROLL_Y : 0u);
  if (flags & EK_UI_NO_HIT) hit &= ~(u32)(EK_UI_CLICKABLE | EK_UI_OPAQUE | EK_UI_TEXT_INPUT | EK_UI_NAV);
  if (flags & EK_UI_DISABLED) hit &= ~(u32)(EK_UI_CLICKABLE | EK_UI_TEXT_INPUT | EK_UI_NAV);
  const u32 takes = EK_UI_CLICKABLE | EK_UI_OPAQUE | EK_UI_TEXT_INPUT | EK_UI_HIT_SCROLL_X | EK_UI_HIT_SCROLL_Y;
  // Unkeyed panels still take the mouse from the game.
  bool hits = b->key.v ? (hit & takes) != 0 : !in_clickable && (hit & EK_UI_OPAQUE);
  bool stops = b->key.v && (hit & EK_UI_NAV);
  if (hits || stops) {
    ek_rect_t visible = ek_ui_intersect(b->rect, *clip);
    u32 next = ui->hit_cur ^ 1u;
    bool seen = visible.width > 0.0f && visible.height > 0.0f;
    if (stops && ui->nav_count[next] < EK_UI_MAX_BOXES) {
      ek_ui_key_t list = ek_ui_list_of(ui, b);
      if (seen || list.v) ui->navs[next][ui->nav_count[next]++] = (ek_ui_nav_t){ b->key, seen ? visible : b->rect, group, list, !seen, hit };
    }
    if (seen) {
      if (hits && ui->hit_count[next] < EK_UI_MAX_BOXES) {
        ui->hits[next][ui->hit_count[next]++] = b->key.v ? (ek_ui_hit_t){ b->key, visible, hit, b->desc.cursor }
                                                         : (ek_ui_hit_t){ b->key, visible, EK_UI_OPAQUE, 0 };
      }
    }
  }
  if (ui->nodes[n].first) {
    ek_rect_t inner = b->desc.clip ? ek_ui_intersect(*clip, b->rect) : *clip;
    bool clickable = in_clickable || (b->key.v && (flags & EK_UI_CLICKABLE));
    for (u32 c = ui->nodes[n].first; c; c = ui->nodes[c].next) ek_ui_emit(ui, c, &inner, clickable, group);
  }
  ui->fx_alpha = fx_alpha;
  ui->fx_scale = fx_scale;
  ui->fx_pivot = fx_pivot;
}

// After layout: the navigation focus scrolls into view in every scrolling box around it.
static void ek_ui_nav_scroll(ek_ui_t *ui) {
  if (!ui->nav_moved || !ui->nav.v) return;
  u32 i = ek_ui_find(ui, ui->nav);
  if (!i || ui->boxes[i].last_frame != ui->frame_index) return;
  ek_rect_t r = ui->boxes[i].rect;
  f32 margin = 8.0f * ui->in.scale;
  for (u32 p = ui->boxes[i].parent; p; p = ui->boxes[p].parent) {
    ek_ui_box_t *s = &ui->boxes[p];
    if (!(s->desc.scroll_x || s->desc.scroll_y)) continue;
    ek_rect_t v = s->rect;
    if (s->desc.scroll_y) {
      if (r.y < v.y + margin) s->scroll_target.y -= v.y + margin - r.y;
      else if (r.y + r.height > v.y + v.height - margin) s->scroll_target.y += r.y + r.height - (v.y + v.height - margin);
    }
    if (s->desc.scroll_x) {
      if (r.x < v.x + margin) s->scroll_target.x -= v.x + margin - r.x;
      else if (r.x + r.width > v.x + v.width - margin) s->scroll_target.x += r.x + r.width - (v.x + v.width - margin);
    }
  }
}

static void ek_ui_dock_frame_end(ek_ui_t *ui); // ek_ui_window.c
static void ek_ui_tabs_frame_end(ek_ui_t *ui);  // ek_ui_window.c
static void ek_ui_keyboard_build(ek_ui_t *ui);  // ek_ui_keyboard.c

// Draw order: the flow, then floating boxes by z (ties: build order), each with its flow subtree.
static void ek_ui_emit_all(ek_ui_t *ui) {
  u32 next = ui->hit_cur ^ 1u;
  ui->hit_count[next] = 0;
  ui->nav_count[next] = 0;
  ek_rect_t screen = { 0.0f, 0.0f, ui->in.size.x, ui->in.size.y };
  ui->fx_alpha = ui->fx_scale = 1.0f;
  ek_ui_emit(ui, 0, &screen, false, (ek_ui_key_t){0});
  // A floating box's z adds to its floating ancestors' (a window's knobs stay
  // on its window when it is raised); built after them, it draws after them on ties.
  u32 *floats = ui->floats, nf = ui->float_count; // nodes, in build order until they are sorted
  for (u32 i = 0; i < nf; i++) {
    ek_ui_box_t *b = ek_ui_at(ui, ui->built[floats[i]]);
    s32 base = 0;
    for (u32 p = b->parent; p; p = ek_ui_at(ui, p)->parent) {
      if (ek_ui_floating(ek_ui_at(ui, p))) {
        base = ek_ui_at(ui, p)->z;
        break;
      }
    }
    b->z = base + b->desc.floating.z;
  }
  for (u32 a = 1; a < nf; a++) { // insertion sort by z: stable, and few floating boxes
    u32 v = floats[a];
    s32 z = ek_ui_at(ui, ui->built[v])->z;
    u32 j = a;
    while (j > 0 && ek_ui_at(ui, ui->built[floats[j - 1u]])->z > z) {
      floats[j] = floats[j - 1u];
      j--;
    }
    floats[j] = v;
  }
  for (u32 a = 0; a < nf; a++) {
    // Clipped like their parent when it clips (a knob in a scrolling list), else by the screen.
    ek_ui_box_t *b = ek_ui_at(ui, ui->built[floats[a]]);
    ek_rect_t clip = screen;
    bool in_clickable = false; // a slider's knob belongs to its track
    ek_ui_key_t group = {0};
    bool past_float = false;
    for (u32 p = b->parent; p; p = ek_ui_at(ui, p)->parent) {
      ek_ui_box_t *q = ek_ui_at(ui, p);
      if (!past_float && q->key.v && (q->desc.flags & EK_UI_CLICKABLE)) in_clickable = true;
      if (!group.v && (q->desc.flags & EK_UI_NAV_GROUP)) group = q->key;
      if (ek_ui_floating(q)) past_float = true;
    }
    if (b->desc.floating.kind == EK_UI_FLOAT_PARENT) {
      for (u32 p = b->parent; p; p = ek_ui_at(ui, p)->parent) {
        ek_ui_box_t *q = ek_ui_at(ui, p);
        if (q->desc.clip) clip = ek_ui_intersect(clip, q->rect);
        if (ek_ui_floating(q)) break;
      }
    }
    // Inside a pop-in (a slider's knob in a popup): its look too.
    ui->fx_alpha = ui->fx_scale = 1.0f;
    for (u32 p = b->parent; p; p = ek_ui_at(ui, p)->parent) {
      if (ek_ui_at(ui, p)->desc.flags & EK_UI_POP_IN) {
        ek_ui_fx_enter(ui, ek_ui_at(ui, p));
        break;
      }
    }
    ek_ui_emit(ui, floats[a], &clip, in_clickable, group);
  }
  ui->hit_cur = next;
}

void ek_ui_frame_end(ek_ui_t *ui) {
  EK_ASSERT(ui->depth == 1 && "ek_ui_box_begin without an end");
  ui->depth = 1;
  ek_ui_toasts_build(ui);
  ek_ui_keyboard_build(ui);
  u32 count = ek_ui_prepare(ui);
  ek_ui_fit(ui, count, 0);
  ek_ui_flow_x(ui, count);
  ek_ui_fit(ui, count, 1);
  ek_ui_flow_y(ui, count);
  ek_ui_emit_all(ui);
  ek_ui_nav_enters(ui);
  ek_ui_nav_scroll(ui);
  ek_ui_dock_frame_end(ui);
  ek_ui_tabs_frame_end(ui);
  // Popups keep their rects (presses outside them close them), and those not
  // built this frame close (unless opened this frame, after their begin).
  for (u32 i = 0; i < ui->popup_count; i++) {
    u32 b = ek_ui_find(ui, ui->popups[i].key);
    if (b && ui->boxes[b].last_frame == ui->frame_index) ui->popups[i].rect = ui->boxes[b].rect;
  }
  for (u32 i = 0; i < ui->popup_count; i++) {
    ek_ui_popup_state_t *p = &ui->popups[i];
    if (p->built != ui->frame_index && p->opened != ui->frame_index) {
      ek_ui_popup_close_from(ui, i);
      break;
    }
  }
  // The held box lets go on release, or when it is gone; focus goes with its box.
  if (ui->in.mouse_released[0] || (ui->active.v && !ek_ui_find(ui, ui->active))) ui->active = (ek_ui_key_t){0};
  if (ui->in.mouse_released[0] || !ui->in.mouse_down[0]) {
    ui->drag_window = (ek_ui_key_t){0};
    ui->drag_docked = false;
  }
  if (ui->focus.v) {
    u32 f = ek_ui_find(ui, ui->focus);
    if (!f || ui->boxes[f].last_frame != ui->frame_index) ui->focus = (ek_ui_key_t){0};
  }
}
