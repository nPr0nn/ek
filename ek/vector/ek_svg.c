// SVG documents (ek_vector.h): our own reader for the subset games and icon
// sets use. Two passes over the tags: the first finds gradients (with their
// stops) and every element with an id (for <use>); the second walks the tree
// with the inherited style, builds each element's shape in its own
// coordinates (gradients in objectBoundingBox units need that box), then
// applies the transform. Nothing is recursive except <use>, which is bounded.
//
// The XML is read leniently: comments, processing instructions, DOCTYPEs and
// CDATA are skipped, entities aren't decoded, mismatched end tags just pop.

#define EK_SVG_MAX_DEPTH 64u
#define EK_SVG_MAX_ATTRS 48u
#define EK_SVG_MAX_GRADIENTS 1024u
#define EK_SVG_MAX_IDS 4096u
#define EK_SVG_MAX_ITEMS 16384u
#define EK_SVG_MAX_STOPS 32u
#define EK_SVG_WORK_CURVES 65536u // one element's curves, while it is built
#define EK_SVG_USE_DEPTH 8u

typedef struct {
  sp_str_t name, value;
} ek_svg_attr_t;

typedef struct {
  sp_str_t name; // local: "svg:path" is "path"
  bool end;      // </name>
  bool empty;    // <name/>
  ek_svg_attr_t attrs[EK_SVG_MAX_ATTRS];
  u32 attr_count;
} ek_svg_tag_t;

static bool ek_svg_eq(sp_str_t a, const c8 *b) {
  u32 n = 0;
  while (b[n]) n++;
  return a.len == n && EK_MEM_EQ(a.data, b, n);
}

static bool ek_svg_space(c8 c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static sp_str_t ek_svg_trim(sp_str_t s) {
  while (s.len && ek_svg_space(s.data[0])) {
    s.data++;
    s.len--;
  }
  while (s.len && ek_svg_space(s.data[s.len - 1u])) s.len--;
  return s;
}

static sp_str_t ek_svg_local(sp_str_t name) {
  for (u32 i = 0; i < name.len; i++) {
    if (name.data[i] == ':') return (sp_str_t){ name.data + i + 1u, name.len - i - 1u };
  }
  return name;
}

// The position of needle in s from at, or s.len.
static u32 ek_svg_find(sp_str_t s, u32 at, const c8 *needle) {
  u32 n = 0;
  while (needle[n]) n++;
  for (u32 i = at; i + n <= s.len; i++) {
    if (EK_MEM_EQ(s.data + i, needle, n)) return i;
  }
  return s.len;
}

// The next tag at or after *pos; false at the end. *start is where it began.
static bool ek_svg_next_tag(sp_str_t s, u32 *pos, ek_svg_tag_t *tag, u32 *start) {
  for (;;) {
    u32 i = *pos;
    while (i < s.len && s.data[i] != '<') i++;
    if (i + 1u >= s.len) {
      *pos = s.len;
      return false;
    }
    *start = i;
    const c8 *p = s.data + i;
    u32 left = s.len - i;
    if (left >= 4 && EK_MEM_EQ(p, "<!--", 4)) {
      *pos = EK_MIN(ek_svg_find(s, i + 4u, "-->") + 3u, s.len);
      continue;
    }
    if (left >= 9 && EK_MEM_EQ(p, "<![CDATA[", 9)) {
      *pos = EK_MIN(ek_svg_find(s, i + 9u, "]]>") + 3u, s.len);
      continue;
    }
    if (p[1] == '?') {
      *pos = EK_MIN(ek_svg_find(s, i + 2u, "?>") + 2u, s.len);
      continue;
    }
    if (p[1] == '!') { // DOCTYPE and friends, with an internal subset in [ ]
      u32 depth = 0, j = i + 2u;
      for (; j < s.len; j++) {
        if (s.data[j] == '[') depth++;
        else if (s.data[j] == ']' && depth) depth--;
        else if (s.data[j] == '>' && !depth) break;
      }
      *pos = EK_MIN(j + 1u, s.len);
      continue;
    }
    *tag = (ek_svg_tag_t){0};
    u32 j = i + 1u;
    if (s.data[j] == '/') {
      tag->end = true;
      j++;
    }
    u32 n0 = j;
    while (j < s.len && !ek_svg_space(s.data[j]) && s.data[j] != '>' && s.data[j] != '/') j++;
    tag->name = ek_svg_local((sp_str_t){ s.data + n0, j - n0 });
    for (;;) {
      while (j < s.len && ek_svg_space(s.data[j])) j++;
      if (j >= s.len) {
        *pos = s.len;
        return !tag->end;
      }
      if (s.data[j] == '>') {
        j++;
        break;
      }
      if (s.data[j] == '/') {
        tag->empty = true;
        j++;
        continue;
      }
      u32 a0 = j;
      while (j < s.len && s.data[j] != '=' && !ek_svg_space(s.data[j]) && s.data[j] != '>' && s.data[j] != '/') j++;
      sp_str_t name = { s.data + a0, j - a0 };
      while (j < s.len && ek_svg_space(s.data[j])) j++;
      if (j >= s.len || s.data[j] != '=') continue; // an attribute without a value: ignored
      j++;
      while (j < s.len && ek_svg_space(s.data[j])) j++;
      if (j >= s.len || (s.data[j] != '"' && s.data[j] != '\'')) continue;
      c8 q = s.data[j++];
      u32 v0 = j;
      while (j < s.len && s.data[j] != q) j++;
      if (tag->attr_count < EK_SVG_MAX_ATTRS) tag->attrs[tag->attr_count++] = (ek_svg_attr_t){ name, { s.data + v0, j - v0 } };
      if (j < s.len) j++;
    }
    *pos = j;
    return true;
  }
}

static sp_str_t ek_svg_attr(const ek_svg_tag_t *t, const c8 *name) {
  for (u32 i = 0; i < t->attr_count; i++) {
    if (ek_svg_eq(t->attrs[i].name, name)) return t->attrs[i].value;
  }
  return (sp_str_t){0};
}

static sp_str_t ek_svg_href(const ek_svg_tag_t *t) {
  sp_str_t h = ek_svg_attr(t, "href");
  if (!h.len) h = ek_svg_attr(t, "xlink:href");
  h = ek_svg_trim(h);
  if (h.len && h.data[0] == '#') return (sp_str_t){ h.data + 1, h.len - 1u };
  return (sp_str_t){0};
}

// ---------------------------------------------------------------------------
// Values

static bool ek_svg_number(sp_str_t s, f32 *out) {
  ek_svg_lex_t l = { s.data, s.data + s.len };
  return ek_svg_lex_number(&l, out);
}

// A length in user units; percentages of ref. Units: px, pt, pc, mm, cm, in, em (16 px).
static f32 ek_svg_length(sp_str_t s, f32 ref, f32 fallback) {
  ek_svg_lex_t l = { s.data, s.data + s.len };
  f32 v;
  if (!ek_svg_lex_number(&l, &v)) return fallback;
  sp_str_t unit = ek_svg_trim((sp_str_t){ l.at, (u32)(l.end - l.at) });
  if (ek_svg_eq(unit, "%")) return v * 0.01f * ref;
  if (ek_svg_eq(unit, "pt")) return v * (4.0f / 3.0f);
  if (ek_svg_eq(unit, "pc")) return v * 16.0f;
  if (ek_svg_eq(unit, "mm")) return v * (96.0f / 25.4f);
  if (ek_svg_eq(unit, "cm")) return v * (96.0f / 2.54f);
  if (ek_svg_eq(unit, "in")) return v * 96.0f;
  if (ek_svg_eq(unit, "em")) return v * 16.0f;
  return v;
}

// A gradient coordinate: a fraction (from "50%" or "0.5") and whether it was a percentage.
static bool ek_svg_coord(sp_str_t s, f32 *out, bool *percent) {
  ek_svg_lex_t l = { s.data, s.data + s.len };
  f32 v;
  if (!ek_svg_lex_number(&l, &v)) return false;
  sp_str_t unit = ek_svg_trim((sp_str_t){ l.at, (u32)(l.end - l.at) });
  *percent = ek_svg_eq(unit, "%");
  *out = *percent ? v * 0.01f : v;
  return true;
}

// CSS named colours, "name rrggbb" pairs.
static const c8 ek_svg_named[] =
  "aliceblue f0f8ff antiquewhite faebd7 aqua 00ffff aquamarine 7fffd4 azure f0ffff beige f5f5dc bisque ffe4c4 "
  "black 000000 blanchedalmond ffebcd blue 0000ff blueviolet 8a2be2 brown a52a2a burlywood deb887 cadetblue 5f9ea0 "
  "chartreuse 7fff00 chocolate d2691e coral ff7f50 cornflowerblue 6495ed cornsilk fff8dc crimson dc143c cyan 00ffff "
  "darkblue 00008b darkcyan 008b8b darkgoldenrod b8860b darkgray a9a9a9 darkgreen 006400 darkgrey a9a9a9 "
  "darkkhaki bdb76b darkmagenta 8b008b darkolivegreen 556b2f darkorange ff8c00 darkorchid 9932cc darkred 8b0000 "
  "darksalmon e9967a darkseagreen 8fbc8f darkslateblue 483d8b darkslategray 2f4f4f darkslategrey 2f4f4f "
  "darkturquoise 00ced1 darkviolet 9400d3 deeppink ff1493 deepskyblue 00bfff dimgray 696969 dimgrey 696969 "
  "dodgerblue 1e90ff firebrick b22222 floralwhite fffaf0 forestgreen 228b22 fuchsia ff00ff gainsboro dcdcdc "
  "ghostwhite f8f8ff gold ffd700 goldenrod daa520 gray 808080 grey 808080 green 008000 greenyellow adff2f "
  "honeydew f0fff0 hotpink ff69b4 indianred cd5c5c indigo 4b0082 ivory fffff0 khaki f0e68c lavender e6e6fa "
  "lavenderblush fff0f5 lawngreen 7cfc00 lemonchiffon fffacd lightblue add8e6 lightcoral f08080 lightcyan e0ffff "
  "lightgoldenrodyellow fafad2 lightgray d3d3d3 lightgreen 90ee90 lightgrey d3d3d3 lightpink ffb6c1 "
  "lightsalmon ffa07a lightseagreen 20b2aa lightskyblue 87cefa lightslategray 778899 lightslategrey 778899 "
  "lightsteelblue b0c4de lightyellow ffffe0 lime 00ff00 limegreen 32cd32 linen faf0e6 magenta ff00ff maroon 800000 "
  "mediumaquamarine 66cdaa mediumblue 0000cd mediumorchid ba55d3 mediumpurple 9370db mediumseagreen 3cb371 "
  "mediumslateblue 7b68ee mediumspringgreen 00fa9a mediumturquoise 48d1cc mediumvioletred c71585 "
  "midnightblue 191970 mintcream f5fffa mistyrose ffe4e1 moccasin ffe4b5 navajowhite ffdead navy 000080 "
  "oldlace fdf5e6 olive 808000 olivedrab 6b8e23 orange ffa500 orangered ff4500 orchid da70d6 palegoldenrod eee8aa "
  "palegreen 98fb98 paleturquoise afeeee palevioletred db7093 papayawhip ffefd5 peachpuff ffdab9 peru cd853f "
  "pink ffc0cb plum dda0dd powderblue b0e0e6 purple 800080 rebeccapurple 663399 red ff0000 rosybrown bc8f8f "
  "royalblue 4169e1 saddlebrown 8b4513 salmon fa8072 sandybrown f4a460 seagreen 2e8b57 seashell fff5ee "
  "sienna a0522d silver c0c0c0 skyblue 87ceeb slateblue 6a5acd slategray 708090 slategrey 708090 snow fffafa "
  "springgreen 00ff7f steelblue 4682b4 tan d2b48c teal 008080 thistle d8bfd8 tomato ff6347 turquoise 40e0d0 "
  "violet ee82ee wheat f5deb3 white ffffff whitesmoke f5f5f5 yellow ffff00 yellowgreen 9acd32 ";

static s32 ek_svg_hex(c8 c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static bool ek_svg_hex_color(const c8 *p, u32 n, ek_color_t *out) {
  if (n != 3 && n != 4 && n != 6 && n != 8) return false;
  u8 v[8];
  for (u32 i = 0; i < n; i++) {
    s32 h = ek_svg_hex(p[i]);
    if (h < 0) return false;
    v[i] = (u8)h;
  }
  if (n == 3 || n == 4) {
    *out = (ek_color_t){ (u8)(v[0] * 17u), (u8)(v[1] * 17u), (u8)(v[2] * 17u), n == 4 ? (u8)(v[3] * 17u) : 255 };
    return true;
  }
  if (n == 6 || n == 8) {
    *out = (ek_color_t){ (u8)(v[0] << 4 | v[1]), (u8)(v[2] << 4 | v[3]), (u8)(v[4] << 4 | v[5]),
                         (u8)(n == 8 ? (v[6] << 4 | v[7]) : 255) };
    return true;
  }
  return false;
}

static u8 ek_svg_byte(f32 v) {
  return (u8)EK_CLAMP(v + 0.5f, 0.0f, 255.0f);
}

bool ek_svg_color(sp_str_t s, ek_color_t *out) {
  s = ek_svg_trim(s);
  if (!s.len) return false;
  if (s.data[0] == '#') return ek_svg_hex_color(s.data + 1, s.len - 1u, out);
  if (s.len > 4 && (EK_MEM_EQ(s.data, "rgb(", 4) || (s.len > 5 && EK_MEM_EQ(s.data, "rgba(", 5)))) {
    ek_svg_lex_t l = { s.data + (s.data[3] == 'a' ? 5 : 4), s.data + s.len };
    f32 c[4] = { 0, 0, 0, 1 };
    for (u32 i = 0; i < 4; i++) {
      ek_svg_lex_space(&l);
      if (l.at < l.end && *l.at == '/') l.at++; // rgb(r g b / a)
      if (!ek_svg_lex_number(&l, &c[i])) {
        if (i < 3) return false;
        break;
      }
      if (l.at < l.end && *l.at == '%') {
        c[i] *= i < 3 ? 2.55f : 0.01f;
        l.at++;
      }
    }
    *out = (ek_color_t){ ek_svg_byte(c[0]), ek_svg_byte(c[1]), ek_svg_byte(c[2]), ek_svg_byte(c[3] * 255.0f) };
    return true;
  }
  if (ek_svg_eq(s, "transparent")) {
    *out = (ek_color_t){0};
    return true;
  }
  // The named colours, case-insensitively.
  const c8 *t = ek_svg_named;
  while (*t) {
    u32 n = 0;
    while (t[n] != ' ') n++;
    bool match = n == s.len;
    for (u32 i = 0; i < n && match; i++) {
      c8 a = s.data[i];
      if (a >= 'A' && a <= 'Z') a = (c8)(a + 32);
      match = a == t[i];
    }
    if (match) return ek_svg_hex_color(t + n + 1u, 6, out);
    t += n + 8u; // name, space, 6 digits, space
  }
  return false;
}

// A transform list: matrix, translate, scale, rotate, skewX, skewY.
static ek_affine_t ek_svg_transform(sp_str_t s) {
  ek_affine_t m = EK_AFFINE_IDENTITY;
  ek_svg_lex_t l = { s.data, s.data + s.len };
  for (;;) {
    ek_svg_lex_space(&l);
    const c8 *n0 = l.at;
    while (l.at < l.end && ((*l.at >= 'a' && *l.at <= 'z') || (*l.at >= 'A' && *l.at <= 'Z'))) l.at++;
    sp_str_t name = { n0, (u32)(l.at - n0) };
    if (!name.len) break;
    ek_svg_lex_space(&l);
    if (l.at >= l.end || *l.at != '(') break;
    l.at++;
    f32 v[6] = {0};
    u32 n = 0;
    while (n < 6 && ek_svg_lex_number(&l, &v[n])) n++;
    ek_svg_lex_space(&l);
    if (l.at < l.end && *l.at == ')') l.at++;
    ek_affine_t t = EK_AFFINE_IDENTITY;
    if (ek_svg_eq(name, "matrix") && n == 6) {
      t = (ek_affine_t){ { v[0], v[2], v[4], v[1], v[3], v[5] } };
    } else if (ek_svg_eq(name, "translate") && n >= 1) {
      t.m[2] = v[0];
      t.m[5] = n >= 2 ? v[1] : 0.0f;
    } else if (ek_svg_eq(name, "scale") && n >= 1) {
      t.m[0] = v[0];
      t.m[4] = n >= 2 ? v[1] : v[0];
    } else if (ek_svg_eq(name, "rotate") && n >= 1) {
      t = ek_affine_make(0.0f, 0.0f, v[0], 1.0f, 1.0f);
      if (n >= 3) { // about (cx, cy)
        ek_affine_t to = { { 1, 0, -v[1], 0, 1, -v[2] } }, back = { { 1, 0, v[1], 0, 1, v[2] } };
        ek_affine_t r = ek_affine_then(&to, &t);
        t = ek_affine_then(&r, &back);
      }
    } else if (ek_svg_eq(name, "skewX") && n >= 1) {
      f32 a = v[0] * (EK_PI / 180.0f);
      t.m[1] = ek_sinf(a) / ek_cosf(a);
    } else if (ek_svg_eq(name, "skewY") && n >= 1) {
      f32 a = v[0] * (EK_PI / 180.0f);
      t.m[3] = ek_sinf(a) / ek_cosf(a);
    }
    m = ek_affine_then(&t, &m); // the list applies right to left
  }
  return m;
}

// ---------------------------------------------------------------------------
// Gradients (pass 1)

typedef struct {
  f32 v;
  bool percent, set;
} ek_svg_coord_t;

typedef struct {
  sp_str_t id, href;
  bool radial;
  bool units_set, user_space;
  bool transform_set;
  ek_affine_t transform;
  bool spread_set;
  ek_svg_spread_t spread;
  ek_svg_coord_t c[5]; // linear: x1 y1 x2 y2; radial: cx cy r (fx fy: ignored)
  u32 stop_count;
  f32 stops[EK_SVG_MAX_STOPS];
  ek_color_t colors[EK_SVG_MAX_STOPS];
} ek_svg_gradient_t;

typedef struct {
  sp_str_t id;
  u32 offset; // the element's tag in the text
} ek_svg_id_t;

// Inherited style.
typedef enum { EK_SVG_SRC_NONE = 0, EK_SVG_SRC_COLOR, EK_SVG_SRC_URL, EK_SVG_SRC_CURRENT } ek_svg_src_kind_t;

typedef struct {
  ek_svg_src_kind_t kind;
  ek_color_t color;
  sp_str_t url;
  ek_color_t fallback; // after a url: "url(#g) red"
  bool has_fallback;
} ek_svg_src_t;

typedef struct {
  ek_affine_t m;
  ek_svg_src_t fill, stroke;
  ek_color_t current; // currentColor
  f32 fill_opacity, stroke_opacity, opacity;
  bool even_odd;
  f32 stroke_width;
  ek_svg_cap_t cap;
  ek_svg_join_t join;
  f32 miter_limit;
  f32 dash, gap, dash_offset;
  bool invisible; // visibility: hidden (inherited, children may override)
  bool hidden;    // display: none or a non-rendering container (the subtree)
} ek_svg_state_t;

typedef struct {
  sp_str_t text;
  ek_arena_t *arena;   // the document's
  ek_arena_t *scratch;
  ek_svg_doc_t *doc;
  ek_svg_item_t *items;
  u32 item_count;
  ek_svg_gradient_t *grads;
  u32 grad_count;
  ek_svg_id_t *ids;
  u32 id_count;
  ek_shape_t work;
  u32 use_depth;
  bool root_seen;
  f32 vw, vh; // the viewport, for percentages
} ek_svg_parser_t;

static void ek_svg_parse_paint(sp_str_t v, ek_svg_src_t *out) {
  v = ek_svg_trim(v);
  if (!v.len || ek_svg_eq(v, "inherit")) return;
  if (ek_svg_eq(v, "none")) {
    *out = (ek_svg_src_t){ .kind = EK_SVG_SRC_NONE };
    return;
  }
  if (ek_svg_eq(v, "currentColor")) {
    *out = (ek_svg_src_t){ .kind = EK_SVG_SRC_CURRENT };
    return;
  }
  if (v.len > 5 && EK_MEM_EQ(v.data, "url(", 4)) {
    u32 close = 4;
    while (close < v.len && v.data[close] != ')') close++;
    sp_str_t id = ek_svg_trim((sp_str_t){ v.data + 4, close - 4u });
    if (id.len && (id.data[0] == '\'' || id.data[0] == '"')) id = (sp_str_t){ id.data + 1, id.len >= 2 ? id.len - 2u : 0u };
    if (id.len && id.data[0] == '#') id = (sp_str_t){ id.data + 1, id.len - 1u };
    *out = (ek_svg_src_t){ .kind = EK_SVG_SRC_URL, .url = id };
    if (close + 1u < v.len) {
      sp_str_t rest = { v.data + close + 1u, v.len - close - 1u };
      out->has_fallback = ek_svg_color(rest, &out->fallback);
    }
    return;
  }
  ek_color_t c = {0};
  if (ek_svg_color(v, &c)) *out = (ek_svg_src_t){ .kind = EK_SVG_SRC_COLOR, .color = c };
}

static f32 ek_svg_opacity(sp_str_t v, f32 fallback) {
  f32 x;
  bool percent;
  if (!ek_svg_coord(v, &x, &percent)) return fallback;
  return EK_CLAMP(x, 0.0f, 1.0f);
}

// One property (an attribute or a style declaration) into the state.
static void ek_svg_property(ek_svg_parser_t *p, ek_svg_state_t *st, sp_str_t name, sp_str_t v) {
  v = ek_svg_trim(v);
  if (ek_svg_eq(v, "inherit")) return;
  f32 scale = ek_affine_scale(&st->m);
  if (ek_svg_eq(name, "fill")) ek_svg_parse_paint(v, &st->fill);
  else if (ek_svg_eq(name, "stroke")) ek_svg_parse_paint(v, &st->stroke);
  else if (ek_svg_eq(name, "color")) ek_svg_color(v, &st->current);
  else if (ek_svg_eq(name, "fill-opacity")) st->fill_opacity = ek_svg_opacity(v, 1.0f);
  else if (ek_svg_eq(name, "stroke-opacity")) st->stroke_opacity = ek_svg_opacity(v, 1.0f);
  else if (ek_svg_eq(name, "opacity")) st->opacity *= ek_svg_opacity(v, 1.0f);
  else if (ek_svg_eq(name, "fill-rule")) st->even_odd = ek_svg_eq(v, "evenodd");
  else if (ek_svg_eq(name, "stroke-width")) st->stroke_width = EK_MAX(ek_svg_length(v, p->vw, 1.0f), 0.0f) * scale;
  else if (ek_svg_eq(name, "stroke-linecap")) {
    st->cap = ek_svg_eq(v, "round") ? EK_SVG_CAP_ROUND : ek_svg_eq(v, "square") ? EK_SVG_CAP_SQUARE : EK_SVG_CAP_BUTT;
  } else if (ek_svg_eq(name, "stroke-linejoin")) {
    st->join = ek_svg_eq(v, "round") ? EK_SVG_JOIN_ROUND : ek_svg_eq(v, "bevel") ? EK_SVG_JOIN_BEVEL : EK_SVG_JOIN_MITER;
  } else if (ek_svg_eq(name, "stroke-miterlimit")) {
    f32 x;
    if (ek_svg_number(v, &x)) st->miter_limit = EK_MAX(x, 1.0f);
  } else if (ek_svg_eq(name, "stroke-dasharray")) {
    st->dash = st->gap = 0.0f;
    ek_svg_lex_t l = { v.data, v.data + v.len };
    f32 a, b;
    if (!ek_svg_eq(v, "none") && ek_svg_lex_number(&l, &a)) {
      if (!ek_svg_lex_number(&l, &b)) b = a;
      if (a > 0.0f || b > 0.0f) {
        st->dash = EK_MAX(a, 0.0f) * scale;
        st->gap = EK_MAX(b, 0.0f) * scale;
      }
    }
  } else if (ek_svg_eq(name, "stroke-dashoffset")) {
    st->dash_offset = ek_svg_length(v, p->vw, 0.0f) * scale;
  } else if (ek_svg_eq(name, "visibility")) {
    st->invisible = ek_svg_eq(v, "hidden") || ek_svg_eq(v, "collapse");
  } else if (ek_svg_eq(name, "display")) {
    if (ek_svg_eq(v, "none")) st->hidden = true;
  } else if (ek_svg_eq(name, "clip-path") || ek_svg_eq(name, "mask") || ek_svg_eq(name, "filter")) {
    if (!ek_svg_eq(v, "none")) p->doc->skipped++;
  }
}

// An element's presentation attributes, then its style="" (which wins).
static void ek_svg_apply(ek_svg_parser_t *p, ek_svg_state_t *st, const ek_svg_tag_t *t) {
  sp_str_t transform = ek_svg_attr(t, "transform");
  if (transform.len) {
    ek_affine_t local = ek_svg_transform(transform);
    st->m = ek_affine_then(&local, &st->m);
  }
  for (u32 i = 0; i < t->attr_count; i++) {
    if (!ek_svg_eq(t->attrs[i].name, "style") && !ek_svg_eq(t->attrs[i].name, "transform")) {
      ek_svg_property(p, st, t->attrs[i].name, t->attrs[i].value);
    }
  }
  sp_str_t style = ek_svg_attr(t, "style");
  u32 i = 0;
  while (i < style.len) {
    u32 colon = i, semi;
    while (colon < style.len && style.data[colon] != ':' && style.data[colon] != ';') colon++;
    semi = colon;
    while (semi < style.len && style.data[semi] != ';') semi++;
    if (colon < semi) {
      sp_str_t name = ek_svg_trim((sp_str_t){ style.data + i, colon - i });
      sp_str_t value = (sp_str_t){ style.data + colon + 1u, semi - colon - 1u };
      // "!important" is noise here.
      for (u32 k = 0; k < value.len; k++) {
        if (value.data[k] == '!') value.len = k;
      }
      ek_svg_property(p, st, name, value);
    }
    i = semi + 1u;
  }
}

static ek_svg_gradient_t *ek_svg_gradient(ek_svg_parser_t *p, sp_str_t id) {
  for (u32 i = 0; i < p->grad_count; i++) {
    if (p->grads[i].id.len == id.len && EK_MEM_EQ(p->grads[i].id.data, id.data, id.len)) return &p->grads[i];
  }
  return NULL;
}

static const c8 *const ek_svg_coord_names[2][5] = { { "x1", "y1", "x2", "y2", NULL }, { "cx", "cy", "r", NULL, NULL } };

static void ek_svg_pass1(ek_svg_parser_t *p) {
  u32 pos = 0, start;
  ek_svg_tag_t tag;
  ek_svg_gradient_t *open = NULL; // the gradient whose stops are being read
  while (ek_svg_next_tag(p->text, &pos, &tag, &start)) {
    if (tag.end) {
      if (ek_svg_eq(tag.name, "linearGradient") || ek_svg_eq(tag.name, "radialGradient")) open = NULL;
      continue;
    }
    sp_str_t id = ek_svg_trim(ek_svg_attr(&tag, "id"));
    if (id.len && p->id_count < EK_SVG_MAX_IDS) p->ids[p->id_count++] = (ek_svg_id_t){ id, start };
    bool linear = ek_svg_eq(tag.name, "linearGradient"), radial = ek_svg_eq(tag.name, "radialGradient");
    if ((linear || radial) && p->grad_count < EK_SVG_MAX_GRADIENTS) {
      ek_svg_gradient_t *g = &p->grads[p->grad_count++];
      *g = (ek_svg_gradient_t){ .id = id, .href = ek_svg_href(&tag), .radial = radial };
      sp_str_t units = ek_svg_trim(ek_svg_attr(&tag, "gradientUnits"));
      if (units.len) {
        g->units_set = true;
        g->user_space = ek_svg_eq(units, "userSpaceOnUse");
      }
      sp_str_t tr = ek_svg_attr(&tag, "gradientTransform");
      if (tr.len) {
        g->transform_set = true;
        g->transform = ek_svg_transform(tr);
      }
      sp_str_t spread = ek_svg_trim(ek_svg_attr(&tag, "spreadMethod"));
      if (spread.len) {
        g->spread_set = true;
        g->spread = ek_svg_eq(spread, "reflect") ? EK_SVG_SPREAD_REFLECT
                    : ek_svg_eq(spread, "repeat") ? EK_SVG_SPREAD_REPEAT : EK_SVG_SPREAD_PAD;
      }
      for (u32 k = 0; k < 5 && ek_svg_coord_names[radial][k]; k++) {
        ek_svg_coord_t *c = &g->c[k];
        c->set = ek_svg_coord(ek_svg_attr(&tag, ek_svg_coord_names[radial][k]), &c->v, &c->percent);
      }
      open = tag.empty ? NULL : g;
      continue;
    }
    if (ek_svg_eq(tag.name, "stop") && open && open->stop_count < EK_SVG_MAX_STOPS) {
      f32 offset = 0.0f;
      bool percent;
      ek_svg_coord(ek_svg_attr(&tag, "offset"), &offset, &percent);
      // stop-color and stop-opacity, as attributes or in style="".
      ek_color_t color = { 0, 0, 0, 255 };
      f32 opacity = 1.0f;
      ek_svg_color(ek_svg_attr(&tag, "stop-color"), &color);
      opacity = ek_svg_opacity(ek_svg_attr(&tag, "stop-opacity"), 1.0f);
      sp_str_t style = ek_svg_attr(&tag, "style");
      u32 i = 0;
      while (i < style.len) {
        u32 colon = i, semi;
        while (colon < style.len && style.data[colon] != ':' && style.data[colon] != ';') colon++;
        semi = colon;
        while (semi < style.len && style.data[semi] != ';') semi++;
        if (colon < semi) {
          sp_str_t name = ek_svg_trim((sp_str_t){ style.data + i, colon - i });
          sp_str_t value = { style.data + colon + 1u, semi - colon - 1u };
          if (ek_svg_eq(name, "stop-color")) ek_svg_color(value, &color);
          if (ek_svg_eq(name, "stop-opacity")) opacity = ek_svg_opacity(value, 1.0f);
        }
        i = semi + 1u;
      }
      color.a = ek_svg_byte((f32)color.a * opacity);
      // Offsets never go back (SVG clamps them to the previous one).
      offset = EK_CLAMP(offset, open->stop_count ? open->stops[open->stop_count - 1u] : 0.0f, 1.0f);
      open->stops[open->stop_count] = offset;
      open->colors[open->stop_count++] = color;
    }
  }
}

// A colour along a stop list at t.
static ek_color_t ek_svg_stop_color(const f32 *stops, const ek_color_t *colors, u32 n, f32 t) {
  if (t <= stops[0]) return colors[0];
  for (u32 i = 1; i < n; i++) {
    if (t <= stops[i]) {
      f32 span = stops[i] - stops[i - 1u], k = span > 0.0f ? (t - stops[i - 1u]) / span : 1.0f;
      ek_color_t a = colors[i - 1u], b = colors[i];
      return (ek_color_t){ ek_svg_byte((f32)a.r + ((f32)b.r - (f32)a.r) * k), ek_svg_byte((f32)a.g + ((f32)b.g - (f32)a.g) * k),
                           ek_svg_byte((f32)a.b + ((f32)b.b - (f32)a.b) * k), ek_svg_byte((f32)a.a + ((f32)b.a - (f32)a.a) * k) };
    }
  }
  return colors[n - 1u];
}

// The paint for a source, for an element whose own box is bbox (local units)
// drawn through m; alpha times opacity.
static ek_svg_paint_t ek_svg_resolve(ek_svg_parser_t *p, const ek_svg_src_t *src, const ek_svg_state_t *st, f32 opacity,
                                     ek_rect_t bbox) {
  ek_svg_paint_t out = {0};
  ek_color_t c = {0};
  switch (src->kind) {
    case EK_SVG_SRC_NONE: return out;
    case EK_SVG_SRC_COLOR: c = src->color; break;
    case EK_SVG_SRC_CURRENT: c = st->current; break;
    case EK_SVG_SRC_URL: {
      ek_svg_gradient_t *g = ek_svg_gradient(p, src->url);
      if (!g) {
        if (!src->has_fallback) return out;
        c = src->fallback;
        break;
      }
      // Attributes and stops come from the first gradient along the href chain that has them.
      ek_svg_gradient_t merged = *g;
      ek_svg_gradient_t *at = g;
      for (u32 hops = 0; hops < 8 && at->href.len; hops++) {
        at = ek_svg_gradient(p, at->href);
        if (!at) break;
        if (!merged.stop_count) {
          merged.stop_count = at->stop_count;
          EK_MEM_COPY(merged.stops, at->stops, sizeof(merged.stops));
          EK_MEM_COPY(merged.colors, at->colors, sizeof(merged.colors));
        }
        if (!merged.units_set && at->units_set) {
          merged.units_set = true;
          merged.user_space = at->user_space;
        }
        if (!merged.transform_set && at->transform_set) {
          merged.transform_set = true;
          merged.transform = at->transform;
        }
        if (!merged.spread_set && at->spread_set) {
          merged.spread_set = true;
          merged.spread = at->spread;
        }
        if (at->radial == merged.radial) {
          for (u32 k = 0; k < 5; k++) {
            if (!merged.c[k].set && at->c[k].set) merged.c[k] = at->c[k];
          }
        }
      }
      if (!merged.stop_count) return out; // no stops: none
      if (merged.stop_count == 1) {
        c = merged.colors[0];
        break;
      }
      out.kind = merged.radial ? EK_SVG_PAINT_RADIAL : EK_SVG_PAINT_LINEAR;
      out.spread = merged.spread;
      // Up to EK_SVG_STOPS: more are resampled evenly between the first and last.
      u32 n = merged.stop_count;
      if (n <= EK_SVG_STOPS) {
        out.stop_count = n;
        for (u32 k = 0; k < n; k++) {
          out.stops[k] = merged.stops[k];
          out.colors[k] = merged.colors[k];
        }
      } else {
        out.stop_count = EK_SVG_STOPS;
        f32 a = merged.stops[0], b = merged.stops[n - 1u];
        for (u32 k = 0; k < EK_SVG_STOPS; k++) {
          f32 t = a + (b - a) * (f32)k / (f32)(EK_SVG_STOPS - 1u);
          out.stops[k] = t;
          out.colors[k] = ek_svg_stop_color(merged.stops, merged.colors, n, t);
        }
      }
      u32 sum[4] = {0};
      for (u32 k = 0; k < out.stop_count; k++) {
        out.colors[k].a = ek_svg_byte((f32)out.colors[k].a * opacity);
        sum[0] += out.colors[k].r;
        sum[1] += out.colors[k].g;
        sum[2] += out.colors[k].b;
        sum[3] += out.colors[k].a;
      }
      out.color = (ek_color_t){ (u8)(sum[0] / out.stop_count), (u8)(sum[1] / out.stop_count), (u8)(sum[2] / out.stop_count),
                                (u8)(sum[3] / out.stop_count) };
      // Gradient space -> local (bounding box units, then the gradient's
      // transform) -> document (the element's transform); t from its inverse.
      bool bbox_units = !merged.user_space;
      f32 ref_w = bbox_units ? 1.0f : p->vw, ref_h = bbox_units ? 1.0f : p->vh;
      f32 diag = bbox_units ? 1.0f : ek_sqrtf(0.5f * (p->vw * p->vw + p->vh * p->vh));
      // Defaults: x1 y1 0, x2 100%, y2 0; cx cy r 50%.
      f32 v[5];
      for (u32 k = 0; k < 5; k++) {
        const ek_svg_coord_t *cd = &merged.c[k];
        f32 ref = merged.radial ? (k == 0 ? ref_w : k == 1 ? ref_h : diag) : (k == 0 || k == 2 ? ref_w : ref_h);
        f32 dflt = merged.radial ? 0.5f * ref : (k == 2 ? ref : 0.0f);
        v[k] = !cd->set ? dflt : (cd->percent && !bbox_units ? cd->v * ref : cd->v);
      }
      ek_affine_t to_doc = merged.transform_set ? merged.transform : EK_AFFINE_IDENTITY;
      if (bbox_units) {
        ek_affine_t box = { { bbox.width, 0.0f, bbox.x, 0.0f, bbox.height, bbox.y } };
        to_doc = ek_affine_then(&to_doc, &box);
      }
      to_doc = ek_affine_then(&to_doc, &st->m);
      ek_affine_t inv = ek_affine_invert(&to_doc);
      const f32 *q = inv.m;
      if (merged.radial) {
        f32 r = EK_MAX(v[2], 1e-6f);
        out.m = (ek_affine_t){ { q[0] / r, q[1] / r, (q[2] - v[0]) / r, q[3] / r, q[4] / r, (q[5] - v[1]) / r } };
      } else {
        f32 dx = v[2] - v[0], dy = v[3] - v[1], l2 = dx * dx + dy * dy;
        if (l2 <= 0.0f) { // a point: the last stop everywhere
          out.kind = EK_SVG_PAINT_COLOR;
          out.color = out.colors[out.stop_count - 1u];
          return out;
        }
        out.m = (ek_affine_t){ { (dx * q[0] + dy * q[3]) / l2, (dx * q[1] + dy * q[4]) / l2,
                                 (dx * (q[2] - v[0]) + dy * (q[5] - v[1])) / l2, 0.0f, 0.0f, 0.0f } };
      }
      return out;
    }
  }
  out.kind = EK_SVG_PAINT_COLOR;
  out.color = c;
  out.color.a = ek_svg_byte((f32)c.a * opacity);
  if (!out.color.a) out.kind = EK_SVG_PAINT_NONE;
  return out;
}

// ---------------------------------------------------------------------------
// Elements (pass 2)

static f32 ek_svg_len_attr(ek_svg_parser_t *p, const ek_svg_tag_t *t, const c8 *name, bool vertical, f32 fallback) {
  return ek_svg_length(ek_svg_attr(t, name), vertical ? p->vh : p->vw, fallback);
}

static void ek_svg_points(ek_shape_t *s, sp_str_t v, bool closed) {
  ek_svg_lex_t l = { v.data, v.data + v.len };
  f32 x, y;
  bool first = true;
  while (ek_svg_lex_number(&l, &x) && ek_svg_lex_number(&l, &y)) {
    if (first) ek_shape_move(s, (ek_vec2_t){ x, y });
    else ek_shape_line(s, (ek_vec2_t){ x, y });
    first = false;
  }
  if (closed) ek_shape_close(s);
}

// The element's geometry into p->work, in its own coordinates. False: not a shape.
static bool ek_svg_geometry(ek_svg_parser_t *p, const ek_svg_tag_t *t) {
  ek_shape_t *s = &p->work;
  ek_shape_reset(s);
  sp_str_t n = t->name;
  if (ek_svg_eq(n, "path")) {
    ek_shape_svg_path(s, ek_svg_attr(t, "d")); // a bad command ends the path; what came before draws (SVG's rule)
  } else if (ek_svg_eq(n, "rect")) {
    f32 x = ek_svg_len_attr(p, t, "x", false, 0.0f), y = ek_svg_len_attr(p, t, "y", true, 0.0f);
    f32 w = ek_svg_len_attr(p, t, "width", false, 0.0f), h = ek_svg_len_attr(p, t, "height", true, 0.0f);
    if (w <= 0.0f || h <= 0.0f) return false;
    sp_str_t rxs = ek_svg_attr(t, "rx"), rys = ek_svg_attr(t, "ry");
    f32 rx = ek_svg_length(rxs, p->vw, -1.0f), ry = ek_svg_length(rys, p->vh, -1.0f);
    if (rx < 0.0f) rx = ry;
    if (ry < 0.0f) ry = rx;
    rx = EK_CLAMP(rx, 0.0f, 0.5f * w);
    ry = EK_CLAMP(ry, 0.0f, 0.5f * h);
    if (rx <= 0.0f || ry <= 0.0f) {
      ek_shape_rect(s, (ek_rect_t){ x, y, w, h }, 0.0f);
    } else {
      ek_vec2_t r = { rx, ry };
      ek_shape_move(s, (ek_vec2_t){ x + rx, y });
      ek_shape_arc(s, (ek_vec2_t){ x + w - rx, y + ry }, r, -90.0f, 0.0f);
      ek_shape_arc(s, (ek_vec2_t){ x + w - rx, y + h - ry }, r, 0.0f, 90.0f);
      ek_shape_arc(s, (ek_vec2_t){ x + rx, y + h - ry }, r, 90.0f, 180.0f);
      ek_shape_arc(s, (ek_vec2_t){ x + rx, y + ry }, r, 180.0f, 270.0f);
      ek_shape_close(s);
    }
  } else if (ek_svg_eq(n, "circle") || ek_svg_eq(n, "ellipse")) {
    f32 cx = ek_svg_len_attr(p, t, "cx", false, 0.0f), cy = ek_svg_len_attr(p, t, "cy", true, 0.0f);
    f32 rx, ry;
    if (n.data[0] == 'c') {
      rx = ry = ek_svg_len_attr(p, t, "r", false, 0.0f);
    } else {
      rx = ek_svg_len_attr(p, t, "rx", false, -1.0f);
      ry = ek_svg_len_attr(p, t, "ry", true, -1.0f);
      if (rx < 0.0f) rx = ry; // SVG 2: auto
      if (ry < 0.0f) ry = rx;
    }
    if (rx <= 0.0f || ry <= 0.0f) return false;
    ek_shape_ellipse(s, (ek_vec2_t){ cx, cy }, (ek_vec2_t){ rx, ry });
  } else if (ek_svg_eq(n, "line")) {
    ek_shape_move(s, (ek_vec2_t){ ek_svg_len_attr(p, t, "x1", false, 0.0f), ek_svg_len_attr(p, t, "y1", true, 0.0f) });
    ek_shape_line(s, (ek_vec2_t){ ek_svg_len_attr(p, t, "x2", false, 0.0f), ek_svg_len_attr(p, t, "y2", true, 0.0f) });
  } else if (ek_svg_eq(n, "polyline") || ek_svg_eq(n, "polygon")) {
    ek_svg_points(s, ek_svg_attr(t, "points"), n.data[4] == 'g');
  } else {
    return false;
  }
  return s->curve_count > 0;
}

static void ek_svg_emit(ek_svg_parser_t *p, const ek_svg_tag_t *t, const ek_svg_state_t *st) {
  if (st->invisible || !ek_svg_geometry(p, t)) return;
  if (p->work.overflow) p->doc->skipped++;
  ek_rect_t bbox = p->work.bounds;
  bool is_line = ek_svg_eq(t->name, "line") || ek_svg_eq(t->name, "polyline");
  ek_svg_item_t it = {
    .fill = is_line ? (ek_svg_paint_t){0} : ek_svg_resolve(p, &st->fill, st, st->fill_opacity * st->opacity, bbox),
    .stroke = st->stroke_width > 0.0f ? ek_svg_resolve(p, &st->stroke, st, st->stroke_opacity * st->opacity, bbox)
                                      : (ek_svg_paint_t){0},
    .even_odd = st->even_odd,
    .stroke_width = st->stroke_width,
    .cap = st->cap,
    .join = st->join,
    .miter_limit = st->miter_limit,
    .dash = st->dash,
    .gap = st->gap,
    .dash_offset = st->dash_offset,
  };
  if (it.fill.kind == EK_SVG_PAINT_NONE && it.stroke.kind == EK_SVG_PAINT_NONE) return;
  if (p->item_count == EK_SVG_MAX_ITEMS) {
    p->doc->skipped++;
    return;
  }
  // The shape, transformed, into the document's arena at its own size.
  ek_shape_transform(&p->work, &st->m);
  it.shape = ek_shape_make(p->arena, p->work.curve_count);
  it.shape.tolerance = p->work.tolerance;
  EK_MEM_COPY(it.shape.curves, p->work.curves, (u64)p->work.curve_count * sizeof(ek_curve_t));
  EK_MEM_COPY(it.shape.ends, p->work.ends, (u64)p->work.contour_count * sizeof(u32));
  it.shape.curve_count = p->work.curve_count;
  it.shape.contour_count = p->work.contour_count;
  it.shape.bounds = p->work.bounds;
  it.shape.start = p->work.start;
  it.shape.pen = p->work.pen;
  p->items[p->item_count++] = it;
}

static bool ek_svg_hiding(sp_str_t n) {
  return ek_svg_eq(n, "defs") || ek_svg_eq(n, "symbol") || ek_svg_eq(n, "clipPath") || ek_svg_eq(n, "mask") ||
         ek_svg_eq(n, "pattern") || ek_svg_eq(n, "marker") || ek_svg_eq(n, "filter") || ek_svg_eq(n, "linearGradient") ||
         ek_svg_eq(n, "radialGradient") || ek_svg_eq(n, "title") || ek_svg_eq(n, "desc") || ek_svg_eq(n, "metadata") ||
         ek_svg_eq(n, "style") || ek_svg_eq(n, "text") || ek_svg_eq(n, "image") || ek_svg_eq(n, "foreignObject") ||
         ek_svg_eq(n, "script");
}

static bool ek_svg_unsupported(sp_str_t n) {
  return ek_svg_eq(n, "style") || ek_svg_eq(n, "text") || ek_svg_eq(n, "image") || ek_svg_eq(n, "foreignObject") ||
         ek_svg_eq(n, "pattern") || ek_svg_eq(n, "filter");
}

static void ek_svg_walk(ek_svg_parser_t *p, u32 pos, bool single, ek_svg_state_t base, bool force_visible);

// The root <svg>'s size and viewBox; nested ones become a transform.
static void ek_svg_viewport(ek_svg_parser_t *p, const ek_svg_tag_t *t, ek_svg_state_t *st) {
  f32 vb[4];
  sp_str_t vbs = ek_svg_attr(t, "viewBox");
  ek_svg_lex_t l = { vbs.data, vbs.data + vbs.len };
  bool has_vb = ek_svg_lex_numbers(&l, vb, 4) && vb[2] > 0.0f && vb[3] > 0.0f;
  if (!p->root_seen) {
    p->root_seen = true;
    f32 w = ek_svg_length(ek_svg_attr(t, "width"), has_vb ? vb[2] : 300.0f, has_vb ? vb[2] : 300.0f);
    f32 h = ek_svg_length(ek_svg_attr(t, "height"), has_vb ? vb[3] : 150.0f, has_vb ? vb[3] : 150.0f);
    p->doc->width = w > 0.0f ? w : 300.0f;
    p->doc->height = h > 0.0f ? h : 150.0f;
    p->doc->view = has_vb ? (ek_rect_t){ vb[0], vb[1], vb[2], vb[3] } : (ek_rect_t){ 0, 0, p->doc->width, p->doc->height };
    p->vw = p->doc->view.width;
    p->vh = p->doc->view.height;
    return;
  }
  f32 x = ek_svg_len_attr(p, t, "x", false, 0.0f), y = ek_svg_len_attr(p, t, "y", true, 0.0f);
  f32 w = ek_svg_len_attr(p, t, "width", false, has_vb ? vb[2] : p->vw);
  f32 h = ek_svg_len_attr(p, t, "height", true, has_vb ? vb[3] : p->vh);
  ek_affine_t m = { { 1, 0, x, 0, 1, y } };
  if (has_vb) { // meet, centred
    f32 k = EK_MIN(w / vb[2], h / vb[3]);
    m = (ek_affine_t){ { k, 0, x + 0.5f * (w - vb[2] * k) - vb[0] * k, 0, k, y + 0.5f * (h - vb[3] * k) - vb[1] * k } };
  }
  st->m = ek_affine_then(&m, &st->m);
}

static void ek_svg_use(ek_svg_parser_t *p, const ek_svg_tag_t *t, const ek_svg_state_t *st) {
  sp_str_t id = ek_svg_href(t);
  if (!id.len || p->use_depth >= EK_SVG_USE_DEPTH) {
    if (id.len) p->doc->skipped++;
    return;
  }
  for (u32 i = 0; i < p->id_count; i++) {
    if (p->ids[i].id.len != id.len || !EK_MEM_EQ(p->ids[i].id.data, id.data, id.len)) continue;
    ek_svg_state_t at = *st;
    ek_affine_t move = { { 1, 0, ek_svg_len_attr(p, t, "x", false, 0.0f), 0, 1, ek_svg_len_attr(p, t, "y", true, 0.0f) } };
    at.m = ek_affine_then(&move, &at.m);
    p->use_depth++;
    ek_svg_walk(p, p->ids[i].offset, true, at, true);
    p->use_depth--;
    return;
  }
}

// Walks tags from pos: the whole document, or (single) one element and its
// children. force_visible: the element is drawn even inside <defs> (a <use>'s target).
static void ek_svg_walk(ek_svg_parser_t *p, u32 pos, bool single, ek_svg_state_t base, bool force_visible) {
  ek_svg_state_t stack[EK_SVG_MAX_DEPTH];
  u32 depth = 0;
  stack[0] = base;
  ek_svg_tag_t tag;
  u32 start;
  bool first = true;
  while (ek_svg_next_tag(p->text, &pos, &tag, &start)) {
    if (tag.end) {
      if (depth) depth--;
      if (single && !depth) return;
      continue;
    }
    ek_svg_state_t st = stack[depth];
    sp_str_t n = tag.name;
    bool container = ek_svg_eq(n, "svg") || ek_svg_eq(n, "g") || ek_svg_eq(n, "a") || ek_svg_eq(n, "switch") ||
                     (first && force_visible && ek_svg_eq(n, "symbol"));
    bool hiding = ek_svg_hiding(n) && !(first && force_visible);
    first = false;
    if (!st.hidden) {
      if (ek_svg_eq(n, "svg")) ek_svg_viewport(p, &tag, &st);
      ek_svg_apply(p, &st, &tag);
      if (hiding) {
        if (ek_svg_unsupported(n)) p->doc->skipped++;
        st.hidden = true;
      } else if (!st.hidden && !container) {
        if (ek_svg_eq(n, "use")) ek_svg_use(p, &tag, &st);
        else ek_svg_emit(p, &tag, &st);
      }
    }
    if (!tag.empty) {
      if (depth + 1u < EK_SVG_MAX_DEPTH) stack[++depth] = st;
      else st.hidden = true; // too deep: its children are left out
    } else if (single && !depth) {
      return;
    }
  }
}

bool ek_svg_parse(sp_str_t text, ek_arena_t *arena, ek_svg_doc_t *out, sp_str_t *error) {
  *out = (ek_svg_doc_t){0};
  if (error) *error = (sp_str_t){0};
  if (ek_svg_find(text, 0, "<svg") == text.len) {
    if (error) *error = sp_str_lit("no <svg> element");
    return false;
  }
  ek_temp_t scratch = ek_scratch_begin(arena);
  ek_svg_parser_t p = {
    .text = text,
    .arena = arena,
    .scratch = scratch.arena,
    .doc = out,
    .items = EK_PUSH_ARRAY(scratch.arena, ek_svg_item_t, EK_SVG_MAX_ITEMS),
    .grads = EK_PUSH_ARRAY(scratch.arena, ek_svg_gradient_t, EK_SVG_MAX_GRADIENTS),
    .ids = EK_PUSH_ARRAY(scratch.arena, ek_svg_id_t, EK_SVG_MAX_IDS),
    .work = ek_shape_make(scratch.arena, EK_SVG_WORK_CURVES),
    .vw = 300.0f,
    .vh = 150.0f,
  };
  ek_svg_pass1(&p);
  ek_svg_state_t root = {
    .m = EK_AFFINE_IDENTITY,
    .fill = { .kind = EK_SVG_SRC_COLOR, .color = { 0, 0, 0, 255 } }, // black, SVG's default
    .current = { 0, 0, 0, 255 },
    .fill_opacity = 1.0f,
    .stroke_opacity = 1.0f,
    .opacity = 1.0f,
    .stroke_width = 1.0f,
    .miter_limit = 4.0f,
  };
  ek_svg_walk(&p, 0, false, root, false);
  // The shapes' tolerance follows the document's size, so it stays exact when drawn large.
  out->items = EK_PUSH_ARRAY(arena, ek_svg_item_t, EK_MAX(p.item_count, 1u));
  EK_MEM_COPY(out->items, p.items, (u64)p.item_count * sizeof(ek_svg_item_t));
  out->item_count = p.item_count;
  if (!p.root_seen) {
    out->width = 300.0f;
    out->height = 150.0f;
    out->view = (ek_rect_t){ 0, 0, 300, 150 };
  }
  ek_temp_end(scratch);
  return true;
}
