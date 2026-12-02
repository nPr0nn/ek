// Pure L2 LaTeX math parser (ek_latex.h).
// Recursive descent with bounded depth (EK_LATEX_TS_MAX_DEPTH), arena-only,
// zero mutable globals. Parse errors return NULL and populate *out_error so
// ek_latex_typeset renders the source in red rather than failing silently.

typedef struct {
  const char *name;
  u32 cp;
  ek_latex_atom_class_t cls;
  bool big_limits; // true: display limits above/below by default (\sum, \prod, \bigcup...)
} ek_latex_sym_t;

static const ek_latex_sym_t EK_LATEX_SYMS[] = {
  // Lowercase Greek (Unicode Mathematical Italic Greek so variables look right in math mode)
  { "alpha",      0x1D6FC, EK_LATEX_ATOM_ORD, false },
  { "beta",       0x1D6FD, EK_LATEX_ATOM_ORD, false },
  { "gamma",      0x1D6FE, EK_LATEX_ATOM_ORD, false },
  { "delta",      0x1D6FF, EK_LATEX_ATOM_ORD, false },
  { "epsilon",    0x1D716, EK_LATEX_ATOM_ORD, false },
  { "varepsilon", 0x1D700, EK_LATEX_ATOM_ORD, false },
  { "zeta",       0x1D701, EK_LATEX_ATOM_ORD, false },
  { "eta",        0x1D702, EK_LATEX_ATOM_ORD, false },
  { "theta",      0x1D703, EK_LATEX_ATOM_ORD, false },
  { "vartheta",   0x1D717, EK_LATEX_ATOM_ORD, false },
  { "iota",       0x1D704, EK_LATEX_ATOM_ORD, false },
  { "kappa",      0x1D705, EK_LATEX_ATOM_ORD, false },
  { "lambda",     0x1D706, EK_LATEX_ATOM_ORD, false },
  { "mu",         0x1D707, EK_LATEX_ATOM_ORD, false },
  { "nu",         0x1D708, EK_LATEX_ATOM_ORD, false },
  { "xi",         0x1D709, EK_LATEX_ATOM_ORD, false },
  { "pi",         0x1D70B, EK_LATEX_ATOM_ORD, false },
  { "varpi",      0x1D71B, EK_LATEX_ATOM_ORD, false },
  { "rho",        0x1D70C, EK_LATEX_ATOM_ORD, false },
  { "varrho",     0x1D71A, EK_LATEX_ATOM_ORD, false },
  { "sigma",      0x1D70E, EK_LATEX_ATOM_ORD, false },
  { "varsigma",   0x1D70D, EK_LATEX_ATOM_ORD, false },
  { "tau",        0x1D70F, EK_LATEX_ATOM_ORD, false },
  { "upsilon",    0x1D710, EK_LATEX_ATOM_ORD, false },
  { "phi",        0x1D719, EK_LATEX_ATOM_ORD, false },
  { "varphi",     0x1D711, EK_LATEX_ATOM_ORD, false },
  { "chi",        0x1D712, EK_LATEX_ATOM_ORD, false },
  { "psi",        0x1D713, EK_LATEX_ATOM_ORD, false },
  { "omega",      0x1D714, EK_LATEX_ATOM_ORD, false },
  // Uppercase Greek (upright by TeX convention)
  { "Gamma",      0x0393, EK_LATEX_ATOM_ORD, false },
  { "Delta",      0x0394, EK_LATEX_ATOM_ORD, false },
  { "Theta",      0x0398, EK_LATEX_ATOM_ORD, false },
  { "Lambda",     0x039B, EK_LATEX_ATOM_ORD, false },
  { "Xi",         0x039E, EK_LATEX_ATOM_ORD, false },
  { "Pi",         0x03A0, EK_LATEX_ATOM_ORD, false },
  { "Sigma",      0x03A3, EK_LATEX_ATOM_ORD, false },
  { "Upsilon",    0x03A5, EK_LATEX_ATOM_ORD, false },
  { "Phi",        0x03A6, EK_LATEX_ATOM_ORD, false },
  { "Psi",        0x03A8, EK_LATEX_ATOM_ORD, false },
  { "Omega",      0x03A9, EK_LATEX_ATOM_ORD, false },
  // Big operators
  { "sum",        0x2211, EK_LATEX_ATOM_OP, true  },
  { "prod",       0x220F, EK_LATEX_ATOM_OP, true  },
  { "coprod",     0x2210, EK_LATEX_ATOM_OP, true  },
  { "int",        0x222B, EK_LATEX_ATOM_OP, false },
  { "iint",       0x222C, EK_LATEX_ATOM_OP, false },
  { "iiint",      0x222D, EK_LATEX_ATOM_OP, false },
  { "oint",       0x222E, EK_LATEX_ATOM_OP, false },
  { "bigcup",     0x22C3, EK_LATEX_ATOM_OP, true  },
  { "bigcap",     0x22C2, EK_LATEX_ATOM_OP, true  },
  { "bigoplus",   0x2A01, EK_LATEX_ATOM_OP, true  },
  { "bigotimes",  0x2A02, EK_LATEX_ATOM_OP, true  },
  { "bigvee",     0x22C1, EK_LATEX_ATOM_OP, true  },
  { "bigwedge",   0x22C0, EK_LATEX_ATOM_OP, true  },
  { "bigsqcup",   0x2A06, EK_LATEX_ATOM_OP, true  },
  // Binary operators
  { "pm",         0x00B1, EK_LATEX_ATOM_BIN, false },
  { "mp",         0x2213, EK_LATEX_ATOM_BIN, false },
  { "times",      0x00D7, EK_LATEX_ATOM_BIN, false },
  { "div",        0x00F7, EK_LATEX_ATOM_BIN, false },
  { "cdot",       0x22C5, EK_LATEX_ATOM_BIN, false },
  { "ast",        0x2217, EK_LATEX_ATOM_BIN, false },
  { "star",       0x22C6, EK_LATEX_ATOM_BIN, false },
  { "circ",       0x2218, EK_LATEX_ATOM_BIN, false },
  { "bullet",     0x2219, EK_LATEX_ATOM_BIN, false },
  { "oplus",      0x2295, EK_LATEX_ATOM_BIN, false },
  { "ominus",     0x2296, EK_LATEX_ATOM_BIN, false },
  { "otimes",     0x2297, EK_LATEX_ATOM_BIN, false },
  { "oslash",     0x2298, EK_LATEX_ATOM_BIN, false },
  { "odot",       0x2299, EK_LATEX_ATOM_BIN, false },
  { "cap",        0x2229, EK_LATEX_ATOM_BIN, false },
  { "cup",        0x222A, EK_LATEX_ATOM_BIN, false },
  { "wedge",      0x2227, EK_LATEX_ATOM_BIN, false },
  { "land",       0x2227, EK_LATEX_ATOM_BIN, false },
  { "vee",        0x2228, EK_LATEX_ATOM_BIN, false },
  { "lor",        0x2228, EK_LATEX_ATOM_BIN, false },
  { "setminus",   0x2216, EK_LATEX_ATOM_BIN, false },
  { "dagger",     0x2020, EK_LATEX_ATOM_BIN, false },
  { "ddagger",    0x2021, EK_LATEX_ATOM_BIN, false },
  { "amalg",      0x2A3F, EK_LATEX_ATOM_BIN, false },
  // Relations
  { "le",         0x2264, EK_LATEX_ATOM_REL, false },
  { "leq",        0x2264, EK_LATEX_ATOM_REL, false },
  { "ge",         0x2265, EK_LATEX_ATOM_REL, false },
  { "geq",        0x2265, EK_LATEX_ATOM_REL, false },
  { "ne",         0x2260, EK_LATEX_ATOM_REL, false },
  { "neq",        0x2260, EK_LATEX_ATOM_REL, false },
  { "equiv",      0x2261, EK_LATEX_ATOM_REL, false },
  { "approx",     0x2248, EK_LATEX_ATOM_REL, false },
  { "sim",        0x223C, EK_LATEX_ATOM_REL, false },
  { "simeq",      0x2243, EK_LATEX_ATOM_REL, false },
  { "cong",       0x2245, EK_LATEX_ATOM_REL, false },
  { "propto",     0x221D, EK_LATEX_ATOM_REL, false },
  { "ll",         0x226A, EK_LATEX_ATOM_REL, false },
  { "gg",         0x226B, EK_LATEX_ATOM_REL, false },
  { "subset",     0x2282, EK_LATEX_ATOM_REL, false },
  { "supset",     0x2283, EK_LATEX_ATOM_REL, false },
  { "subseteq",   0x2286, EK_LATEX_ATOM_REL, false },
  { "supseteq",   0x2287, EK_LATEX_ATOM_REL, false },
  { "in",         0x2208, EK_LATEX_ATOM_REL, false },
  { "ni",         0x220B, EK_LATEX_ATOM_REL, false },
  { "notin",      0x2209, EK_LATEX_ATOM_REL, false },
  { "mid",        0x2223, EK_LATEX_ATOM_REL, false },
  { "parallel",   0x2225, EK_LATEX_ATOM_REL, false },
  { "perp",       0x22A5, EK_LATEX_ATOM_REL, false },
  { "vdash",      0x22A2, EK_LATEX_ATOM_REL, false },
  { "models",     0x22A8, EK_LATEX_ATOM_REL, false },
  { "prec",       0x227A, EK_LATEX_ATOM_REL, false },
  { "succ",       0x227B, EK_LATEX_ATOM_REL, false },
  { "colon",      0x003A, EK_LATEX_ATOM_PUNCT, false },
  // Arrows
  { "to",                 0x2192, EK_LATEX_ATOM_REL, false },
  { "rightarrow",         0x2192, EK_LATEX_ATOM_REL, false },
  { "leftarrow",          0x2190, EK_LATEX_ATOM_REL, false },
  { "gets",               0x2190, EK_LATEX_ATOM_REL, false },
  { "leftrightarrow",     0x2194, EK_LATEX_ATOM_REL, false },
  { "Rightarrow",         0x21D2, EK_LATEX_ATOM_REL, false },
  { "implies",            0x27F9, EK_LATEX_ATOM_REL, false },
  { "Leftarrow",          0x21D0, EK_LATEX_ATOM_REL, false },
  { "Leftrightarrow",     0x21D4, EK_LATEX_ATOM_REL, false },
  { "iff",                0x27FA, EK_LATEX_ATOM_REL, false },
  { "mapsto",             0x21A6, EK_LATEX_ATOM_REL, false },
  { "longrightarrow",     0x27F6, EK_LATEX_ATOM_REL, false },
  { "longleftarrow",      0x27F5, EK_LATEX_ATOM_REL, false },
  { "longleftrightarrow", 0x27F7, EK_LATEX_ATOM_REL, false },
  { "Longrightarrow",     0x27F9, EK_LATEX_ATOM_REL, false },
  { "Longleftarrow",      0x27F8, EK_LATEX_ATOM_REL, false },
  { "Longleftrightarrow", 0x27FA, EK_LATEX_ATOM_REL, false },
  { "uparrow",            0x2191, EK_LATEX_ATOM_REL, false },
  { "downarrow",          0x2193, EK_LATEX_ATOM_REL, false },
  { "updownarrow",        0x2195, EK_LATEX_ATOM_REL, false },
  { "nearrow",            0x2197, EK_LATEX_ATOM_REL, false },
  { "searrow",            0x2198, EK_LATEX_ATOM_REL, false },
  { "swarrow",            0x2199, EK_LATEX_ATOM_REL, false },
  { "nwarrow",            0x2196, EK_LATEX_ATOM_REL, false },
  // Ordinary symbols & punctuation
  { "infty",      0x221E, EK_LATEX_ATOM_ORD, false },
  { "partial",    0x2202, EK_LATEX_ATOM_ORD, false },
  { "nabla",      0x2207, EK_LATEX_ATOM_ORD, false },
  { "forall",     0x2200, EK_LATEX_ATOM_ORD, false },
  { "exists",     0x2203, EK_LATEX_ATOM_ORD, false },
  { "nexists",    0x2204, EK_LATEX_ATOM_ORD, false },
  { "emptyset",   0x2205, EK_LATEX_ATOM_ORD, false },
  { "varnothing", 0x2205, EK_LATEX_ATOM_ORD, false },
  { "neg",        0x00AC, EK_LATEX_ATOM_ORD, false },
  { "lnot",       0x00AC, EK_LATEX_ATOM_ORD, false },
  { "top",        0x22A4, EK_LATEX_ATOM_ORD, false },
  { "bot",        0x22A5, EK_LATEX_ATOM_ORD, false },
  { "angle",      0x2220, EK_LATEX_ATOM_ORD, false },
  { "triangle",   0x25B3, EK_LATEX_ATOM_ORD, false },
  { "square",     0x25A1, EK_LATEX_ATOM_ORD, false },
  { "blacksquare",0x25A0, EK_LATEX_ATOM_ORD, false },
  { "diamond",    0x22C4, EK_LATEX_ATOM_ORD, false },
  { "hbar",       0x210F, EK_LATEX_ATOM_ORD, false },
  { "ell",        0x2113, EK_LATEX_ATOM_ORD, false },
  { "wp",         0x2118, EK_LATEX_ATOM_ORD, false },
  { "Re",         0x211C, EK_LATEX_ATOM_ORD, false },
  { "Im",         0x2111, EK_LATEX_ATOM_ORD, false },
  { "aleph",      0x2135, EK_LATEX_ATOM_ORD, false },
  { "prime",      0x2032, EK_LATEX_ATOM_ORD, false },
  { "dots",       0x2026, EK_LATEX_ATOM_ORD, false },
  { "ldots",      0x2026, EK_LATEX_ATOM_ORD, false },
  { "cdots",      0x22EF, EK_LATEX_ATOM_ORD, false },
  { "vdots",      0x22EE, EK_LATEX_ATOM_ORD, false },
  { "ddots",      0x22F1, EK_LATEX_ATOM_ORD, false },
  { "degree",     0x00B0, EK_LATEX_ATOM_ORD, false },
  { "therefore",  0x2234, EK_LATEX_ATOM_REL, false },
  { "because",    0x2235, EK_LATEX_ATOM_REL, false },
  // Delimiters as plain symbols
  { "langle",     0x27E8, EK_LATEX_ATOM_OPEN,  false },
  { "rangle",     0x27E9, EK_LATEX_ATOM_CLOSE, false },
  { "lfloor",     0x230A, EK_LATEX_ATOM_OPEN,  false },
  { "rfloor",     0x230B, EK_LATEX_ATOM_CLOSE, false },
  { "lceil",      0x2308, EK_LATEX_ATOM_OPEN,  false },
  { "rceil",      0x2309, EK_LATEX_ATOM_CLOSE, false },
  { "lbrace",     0x007B, EK_LATEX_ATOM_OPEN,  false },
  { "rbrace",     0x007D, EK_LATEX_ATOM_CLOSE, false },
  { "vert",       0x007C, EK_LATEX_ATOM_ORD,   false },
  { "Vert",       0x2016, EK_LATEX_ATOM_ORD,   false },
  { "backslash",  0x2216, EK_LATEX_ATOM_ORD,   false },
};

typedef struct {
  const char *name;
  bool limits; // true: \lim, \max, \min, \sup, \inf, \det, \gcd, \Pr
} ek_latex_func_t;

static const ek_latex_func_t EK_LATEX_FUNCS[] = {
  { "sin", false }, { "cos", false }, { "tan", false }, { "cot", false },
  { "sec", false }, { "csc", false }, { "arcsin", false }, { "arccos", false },
  { "arctan", false }, { "sinh", false }, { "cosh", false }, { "tanh", false },
  { "coth", false }, { "exp", false }, { "ln", false }, { "log", false },
  { "lg", false }, { "arg", false }, { "deg", false }, { "dim", false },
  { "hom", false }, { "ker", false }, { "mod", false },
  { "lim", true }, { "limsup", true }, { "liminf", true }, { "sup", true },
  { "inf", true }, { "max", true }, { "min", true }, { "det", true },
  { "gcd", true }, { "Pr", true },
};

u32 ek_latex_styled_codepoint(u32 cp, ek_latex_font_variant_e style) {
  if (style == EK_LATEX_FONT_RM || style == EK_LATEX_FONT_TEXT) return cp;
  if (style == EK_LATEX_FONT_DEFAULT || style == EK_LATEX_FONT_IT) {
    if (cp >= 'A' && cp <= 'Z') return 0x1D434u + (cp - 'A');
    if (cp >= 'a' && cp <= 'z') {
      if (cp == 'h') return 0x210Eu; // Planck constant (BMP hole)
      return 0x1D44Eu + (cp - 'a');
    }
    return cp;
  }
  if (style == EK_LATEX_FONT_BF) {
    if (cp >= 'A' && cp <= 'Z') return 0x1D400u + (cp - 'A');
    if (cp >= 'a' && cp <= 'z') return 0x1D41Au + (cp - 'a');
    if (cp >= '0' && cp <= '9') return 0x1D7CEu + (cp - '0');
    return cp;
  }
  if (style == EK_LATEX_FONT_SF) {
    if (cp >= 'A' && cp <= 'Z') return 0x1D5A0u + (cp - 'A');
    if (cp >= 'a' && cp <= 'z') return 0x1D5BAu + (cp - 'a');
    if (cp >= '0' && cp <= '9') return 0x1D7E2u + (cp - '0');
    return cp;
  }
  if (style == EK_LATEX_FONT_TT) {
    if (cp >= 'A' && cp <= 'Z') return 0x1D670u + (cp - 'A');
    if (cp >= 'a' && cp <= 'z') return 0x1D68Au + (cp - 'a');
    if (cp >= '0' && cp <= '9') return 0x1D7F6u + (cp - '0');
    return cp;
  }
  if (style == EK_LATEX_FONT_BB) {
    switch (cp) {
      case 'C': return 0x2102u;
      case 'H': return 0x210Du;
      case 'N': return 0x2115u;
      case 'P': return 0x2119u;
      case 'Q': return 0x211Au;
      case 'R': return 0x211Du;
      case 'Z': return 0x2124u;
      default: break;
    }
    if (cp >= 'A' && cp <= 'Z') return 0x1D538u + (cp - 'A');
    if (cp >= 'a' && cp <= 'z') return 0x1D552u + (cp - 'a');
    if (cp >= '0' && cp <= '9') return 0x1D7D8u + (cp - '0');
    return cp;
  }
  if (style == EK_LATEX_FONT_CAL || style == EK_LATEX_FONT_SCR) {
    switch (cp) {
      case 'B': return 0x212Cu;
      case 'E': return 0x2130u;
      case 'F': return 0x2131u;
      case 'H': return 0x210Bu;
      case 'I': return 0x2110u;
      case 'L': return 0x2112u;
      case 'M': return 0x2133u;
      case 'R': return 0x211Bu;
      case 'e': return 0x212Fu;
      case 'g': return 0x210Au;
      case 'o': return 0x2134u;
      default: break;
    }
    if (cp >= 'A' && cp <= 'Z') return 0x1D49Cu + (cp - 'A');
    if (cp >= 'a' && cp <= 'z') return 0x1D4B6u + (cp - 'a');
    return cp;
  }
  if (style == EK_LATEX_FONT_FRAK) {
    switch (cp) {
      case 'C': return 0x212Du;
      case 'H': return 0x210Cu;
      case 'I': return 0x2111u;
      case 'R': return 0x211Cu;
      case 'Z': return 0x2128u;
      default: break;
    }
    if (cp >= 'A' && cp <= 'Z') return 0x1D504u + (cp - 'A');
    if (cp >= 'a' && cp <= 'z') return 0x1D51Eu + (cp - 'a');
    return cp;
  }
  return cp;
}

static bool ek_latex_parse_color(sp_str_t s, ek_color_t *out) {
  if (s.len == 7 && s.data[0] == '#') {
    u32 v = 0;
    for (u32 i = 1; i < 7; i++) {
      c8 c = s.data[i];
      u32 d = (c >= '0' && c <= '9') ? (u32)(c - '0')
            : (c >= 'a' && c <= 'f') ? (u32)(c - 'a' + 10)
            : (c >= 'A' && c <= 'F') ? (u32)(c - 'A' + 10) : 16u;
      if (d >= 16u) return false;
      v = (v << 4) | d;
    }
    *out = EK_COLOR((u8)(v >> 16), (u8)(v >> 8), (u8)v, 255);
    return true;
  }
  const struct { const char *name; u8 r, g, b; } named[] = {
    { "white",   0xFF, 0xFF, 0xFF }, { "black",   0x12, 0x14, 0x1A },
    { "red",     0xFC, 0x62, 0x55 }, { "green",   0x83, 0xC1, 0x67 },
    { "blue",    0x58, 0xC4, 0xDD }, { "yellow",  0xFF, 0xFF, 0x00 },
    { "gold",    0xF5, 0xC5, 0x42 }, { "cyan",    0x58, 0xC4, 0xDD },
    { "magenta", 0xE6, 0x7E, 0xB8 }, { "orange",  0xFF, 0x86, 0x2F },
    { "purple",  0x9A, 0x72, 0xAC }, { "pink",    0xFC, 0x62, 0x8B },
    { "teal",    0x5C, 0xD0, 0xB3 }, { "gray",    0x88, 0x8F, 0x9E },
    { "grey",    0x88, 0x8F, 0x9E },
  };
  for (u32 i = 0; i < EK_ARRAY_COUNT(named); i++) {
    if (sp_str_equal_cstr(s, named[i].name)) {
      *out = EK_COLOR(named[i].r, named[i].g, named[i].b, 255);
      return true;
    }
  }
  return false;
}

static u32 ek_latex_fnv1a(sp_str_t s) {
  u32 h = 2166136261u;
  for (u32 i = 0; i < s.len; i++) h = (h ^ (u8)s.data[i]) * 16777619u;
  return h ? h : 1u;
}

typedef struct {
  ek_arena_t *arena;
  const c8 *src;
  u32 len;
  u32 pos;
  u32 depth;
  bool err;
  sp_str_t err_msg;
} ek_latex_parser_t;

static void ek_mp_error(ek_latex_parser_t *p, const char *msg) {
  if (!p->err) {
    p->err = true;
    p->err_msg = sp_cstr_as_str(msg);
  }
}

static void ek_mp_skip_ws(ek_latex_parser_t *p) {
  while (p->pos < p->len) {
    c8 c = p->src[p->pos];
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r') p->pos++;
    else if (c == '%') { while (p->pos < p->len && p->src[p->pos] != '\n') p->pos++; }
    else break;
  }
}

static bool ek_mp_alpha(c8 c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

// Reads a control sequence after the leading '\'.
static sp_str_t ek_mp_read_cmd(ek_latex_parser_t *p) {
  p->pos++; // skip '\'
  if (p->pos >= p->len) return (sp_str_t){0};
  u32 start = p->pos;
  if (ek_mp_alpha(p->src[p->pos])) {
    while (p->pos < p->len && ek_mp_alpha(p->src[p->pos])) p->pos++;
  } else {
    p->pos++; // single non-alpha char (\{, \,, \\, \ , ...)
  }
  return (sp_str_t){ p->src + start, p->pos - start };
}

// Reads raw brace-delimited string {...} (for \text, \color, \ek, \begin, \end).
static bool ek_mp_read_braced_text(ek_latex_parser_t *p, sp_str_t *out) {
  ek_mp_skip_ws(p);
  if (p->pos >= p->len || p->src[p->pos] != '{') {
    ek_mp_error(p, "expected '{'");
    return false;
  }
  p->pos++;
  u32 start = p->pos;
  u32 nesting = 1;
  while (p->pos < p->len && nesting > 0) {
    c8 c = p->src[p->pos];
    if (c == '\\' && p->pos + 1u < p->len) p->pos += 2u;
    else if (c == '{') { nesting++; p->pos++; }
    else if (c == '}') { nesting--; if (nesting > 0) p->pos++; }
    else p->pos++;
  }
  if (nesting != 0) {
    ek_mp_error(p, "unclosed '{'");
    return false;
  }
  *out = (sp_str_t){ p->src + start, p->pos - start };
  p->pos++; // skip closing '}'
  return true;
}

// Reads a delimiter token after \left, \right, \middle, \big, etc. Returns 0 for '.'.
static bool ek_mp_read_delim(ek_latex_parser_t *p, u32 *out_cp) {
  ek_mp_skip_ws(p);
  if (p->pos >= p->len) { ek_mp_error(p, "expected delimiter"); return false; }
  c8 c = p->src[p->pos];
  if (c == '.') { p->pos++; *out_cp = 0u; return true; }
  if (c == '(' || c == ')' || c == '[' || c == ']' || c == '|' || c == '/' || c == '<' || c == '>') {
    p->pos++;
    *out_cp = c == '<' ? 0x27E8u : (c == '>' ? 0x27E9u : (u32)(u8)c);
    return true;
  }
  if (c == '\\') {
    sp_str_t cmd = ek_mp_read_cmd(p);
    if (sp_str_equal_cstr(cmd, "{") || sp_str_equal_cstr(cmd, "lbrace")) { *out_cp = '{'; return true; }
    if (sp_str_equal_cstr(cmd, "}") || sp_str_equal_cstr(cmd, "rbrace")) { *out_cp = '}'; return true; }
    if (sp_str_equal_cstr(cmd, "|") || sp_str_equal_cstr(cmd, "Vert") || sp_str_equal_cstr(cmd, "lVert") ||
        sp_str_equal_cstr(cmd, "rVert")) { *out_cp = 0x2016u; return true; }
    if (sp_str_equal_cstr(cmd, "vert") || sp_str_equal_cstr(cmd, "lvert") || sp_str_equal_cstr(cmd, "rvert")) {
      *out_cp = '|'; return true;
    }
    if (sp_str_equal_cstr(cmd, "langle")) { *out_cp = 0x27E8u; return true; }
    if (sp_str_equal_cstr(cmd, "rangle")) { *out_cp = 0x27E9u; return true; }
    if (sp_str_equal_cstr(cmd, "lfloor")) { *out_cp = 0x230Au; return true; }
    if (sp_str_equal_cstr(cmd, "rfloor")) { *out_cp = 0x230Bu; return true; }
    if (sp_str_equal_cstr(cmd, "lceil"))  { *out_cp = 0x2308u; return true; }
    if (sp_str_equal_cstr(cmd, "rceil"))  { *out_cp = 0x2309u; return true; }
    if (sp_str_equal_cstr(cmd, "backslash")) { *out_cp = 0x2216u; return true; }
    if (sp_str_equal_cstr(cmd, "uparrow")) { *out_cp = 0x2191u; return true; }
    if (sp_str_equal_cstr(cmd, "downarrow")) { *out_cp = 0x2193u; return true; }
    if (sp_str_equal_cstr(cmd, "updownarrow")) { *out_cp = 0x2195u; return true; }
  }
  ek_mp_error(p, "unknown delimiter");
  return false;
}

static ek_latex_node_t *ek_mp_node(ek_latex_parser_t *p, ek_latex_node_kind_t kind) {
  ek_latex_node_t *n = EK_PUSH(p->arena, ek_latex_node_t);
  n->kind = kind;
  return n;
}

typedef enum {
  EK_MP_STOP_EOF = 0,
  EK_MP_STOP_BRACE,   // '}'
  EK_MP_STOP_BRACKET, // ']'
  EK_MP_STOP_RIGHT,   // \right
  EK_MP_STOP_ARRAY,   // '&', '\\', or \end{...}
} ek_mp_stop_t;

static ek_latex_node_t *ek_mp_parse_seq(ek_latex_parser_t *p, ek_mp_stop_t stop, u32 *out_stop_hit);
static ek_latex_node_t *ek_mp_parse_arg(ek_latex_parser_t *p);

static bool ek_mp_peek_cmd(const ek_latex_parser_t *p, const char *name) {
  if (p->pos >= p->len || p->src[p->pos] != '\\') return false;
  u32 i = p->pos + 1u;
  if (i >= p->len) return false;
  u32 nlen = 0;
  while (name[nlen]) nlen++;
  if (nlen == 1 && !ek_mp_alpha(name[0])) {
    return p->src[i] == name[0];
  }
  if (i + nlen > p->len) return false;
  for (u32 k = 0; k < nlen; k++) if (p->src[i + k] != name[k]) return false;
  return (i + nlen >= p->len) || !ek_mp_alpha(p->src[i + nlen]);
}

// Decodes one UTF-8 codepoint from p->src[p->pos].
static u32 ek_mp_read_utf8(ek_latex_parser_t *p) {
  u8 b0 = (u8)p->src[p->pos++];
  if (b0 < 0x80u) return b0;
  u32 cp = 0;
  u32 extra = 0;
  if ((b0 & 0xE0u) == 0xC0u) { cp = b0 & 0x1Fu; extra = 1; }
  else if ((b0 & 0xF0u) == 0xE0u) { cp = b0 & 0x0Fu; extra = 2; }
  else if ((b0 & 0xF8u) == 0xF0u) { cp = b0 & 0x07u; extra = 3; }
  else return 0xFFFDu;
  for (u32 i = 0; i < extra && p->pos < p->len; i++) {
    u8 bx = (u8)p->src[p->pos];
    if ((bx & 0xC0u) != 0x80u) return 0xFFFDu;
    cp = (cp << 6) | (bx & 0x3Fu);
    p->pos++;
  }
  return cp;
}

static ek_latex_node_t *ek_mp_parse_env(ek_latex_parser_t *p, sp_str_t env) {
  ek_latex_array_kind_t ak = EK_LATEX_ARRAY_MATRIX;
  if (sp_str_equal_cstr(env, "matrix")) ak = EK_LATEX_ARRAY_MATRIX;
  else if (sp_str_equal_cstr(env, "pmatrix")) ak = EK_LATEX_ARRAY_PMATRIX;
  else if (sp_str_equal_cstr(env, "bmatrix")) ak = EK_LATEX_ARRAY_BMATRIX;
  else if (sp_str_equal_cstr(env, "Bmatrix")) ak = EK_LATEX_ARRAY_BRMATRIX;
  else if (sp_str_equal_cstr(env, "vmatrix")) ak = EK_LATEX_ARRAY_VMATRIX;
  else if (sp_str_equal_cstr(env, "Vmatrix")) ak = EK_LATEX_ARRAY_DVMATRIX;
  else if (sp_str_equal_cstr(env, "cases"))   ak = EK_LATEX_ARRAY_CASES;
  else if (sp_str_equal_cstr(env, "aligned") || sp_str_equal_cstr(env, "align") ||
           sp_str_equal_cstr(env, "align*") || sp_str_equal_cstr(env, "gathered")) ak = EK_LATEX_ARRAY_ALIGNED;
  else if (sp_str_equal_cstr(env, "array")) {
    sp_str_t colspec = {0};
    ek_mp_read_braced_text(p, &colspec);
    ak = EK_LATEX_ARRAY_MATRIX;
  } else {
    ek_mp_error(p, "unknown environment");
    return NULL;
  }

  // Collect up to 32 rows x 16 cols into temporary arrays on scratch, then copy to p->arena.
  #define EK_MP_MAX_CELLS 256u
  ek_latex_node_t *tmp[EK_MP_MAX_CELLS];
  u32 row_lens[32] = {0};
  u32 r = 0, c = 0, max_c = 1, total = 0;

  while (p->pos < p->len && !p->err) {
    u32 hit = 0;
    ek_latex_node_t *cell = ek_mp_parse_seq(p, EK_MP_STOP_ARRAY, &hit);
    if (p->err) return NULL;
    if (total < EK_MP_MAX_CELLS && r < 32u) {
      tmp[total++] = cell;
      c++;
      if (c > max_c) max_c = c;
    }
    if (hit == 1u) { // '&'
      continue;
    } else if (hit == 2u) { // '\\'
      if (r < 32u) row_lens[r] = c;
      r++;
      c = 0;
      ek_mp_skip_ws(p);
      // Allow optional trailing \\ right before \end{...}
      if (ek_mp_peek_cmd(p, "end")) {
        ek_mp_read_cmd(p);
        sp_str_t end_env = {0};
        if (!ek_mp_read_braced_text(p, &end_env) || !sp_str_equal(env, end_env)) {
          ek_mp_error(p, "mismatched \\end");
          return NULL;
        }
        break;
      }
    } else if (hit == 3u) { // \end{...}
      if (r < 32u) row_lens[r] = c;
      r++;
      sp_str_t end_env = {0};
      if (!ek_mp_read_braced_text(p, &end_env) || !sp_str_equal(env, end_env)) {
        ek_mp_error(p, "mismatched \\end");
        return NULL;
      }
      break;
    } else {
      ek_mp_error(p, "missing \\end");
      return NULL;
    }
  }
  if (!r) r = 1;
  ek_latex_node_t *arr = ek_mp_node(p, EK_LATEX_NODE_ARRAY);
  arr->cls = EK_LATEX_ATOM_INNER;
  arr->subkind = (u8)ak;
  arr->rows = r;
  arr->cols = max_c;
  arr->cells = EK_PUSH_ARRAY(p->arena, ek_latex_node_t *, (u64)r * max_c);
  u32 k = 0;
  for (u32 ri = 0; ri < r; ri++) {
    for (u32 ci = 0; ci < row_lens[ri]; ci++) {
      if (k < total && ci < max_c) arr->cells[ri * max_c + ci] = tmp[k];
      k++;
    }
  }
  return arr;
}

static ek_latex_node_t *ek_mp_parse_atom(ek_latex_parser_t *p) {
  if (p->depth >= EK_LATEX_TS_MAX_DEPTH) {
    ek_mp_error(p, "expression nested too deeply");
    return NULL;
  }
  ek_mp_skip_ws(p);
  if (p->pos >= p->len) return NULL;
  c8 c = p->src[p->pos];

  // Braced group {...}
  if (c == '{') {
    p->pos++;
    p->depth++;
    ek_latex_node_t *inner = ek_mp_parse_seq(p, EK_MP_STOP_BRACE, NULL);
    p->depth--;
    if (p->err) return NULL;
    if (p->pos >= p->len || p->src[p->pos] != '}') {
      ek_mp_error(p, "unclosed '{'");
      return NULL;
    }
    p->pos++;
    return inner;
  }

  // Control sequence \...
  if (c == '\\') {
    sp_str_t cmd = ek_mp_read_cmd(p);
    if (!cmd.len) { ek_mp_error(p, "dangling '\\'"); return NULL; }

    // Spaces
    if (sp_str_equal_cstr(cmd, ","))      { ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_SPACE); n->value = 3.0f / 18.0f; return n; }
    if (sp_str_equal_cstr(cmd, ":") || sp_str_equal_cstr(cmd, ">")) { ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_SPACE); n->value = 4.0f / 18.0f; return n; }
    if (sp_str_equal_cstr(cmd, ";"))      { ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_SPACE); n->value = 5.0f / 18.0f; return n; }
    if (sp_str_equal_cstr(cmd, "!"))      { ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_SPACE); n->value = -3.0f / 18.0f; return n; }
    if (sp_str_equal_cstr(cmd, " "))      { ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_SPACE); n->value = 0.35f; return n; }
    if (sp_str_equal_cstr(cmd, "quad"))   { ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_SPACE); n->value = 1.0f; return n; }
    if (sp_str_equal_cstr(cmd, "qquad"))  { ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_SPACE); n->value = 2.0f; return n; }
    if (sp_str_equal_cstr(cmd, "thinspace")) { ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_SPACE); n->value = 3.0f / 18.0f; return n; }

    // Escaped literal characters
    if (cmd.len == 1) {
      c8 e = cmd.data[0];
      if (e == '{' || e == '}' || e == '%' || e == '#' || e == '&' || e == '_' || e == '$') {
        ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_SYMBOL);
        n->codepoint = (u32)(u8)e;
        n->cls = e == '{' ? EK_LATEX_ATOM_OPEN : (e == '}' ? EK_LATEX_ATOM_CLOSE : EK_LATEX_ATOM_ORD);
        return n;
      }
      if (e == '|') {
        ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_SYMBOL);
        n->codepoint = 0x2016u;
        n->cls = EK_LATEX_ATOM_ORD;
        return n;
      }
    }

    // Fractions & binomials
    if (sp_str_equal_cstr(cmd, "frac") || sp_str_equal_cstr(cmd, "dfrac") || sp_str_equal_cstr(cmd, "tfrac") ||
        sp_str_equal_cstr(cmd, "binom") || sp_str_equal_cstr(cmd, "dbinom") || sp_str_equal_cstr(cmd, "tbinom")) {
      ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_FRAC);
      n->cls = EK_LATEX_ATOM_INNER;
      n->flag = (cmd.data[0] == 'b' || (cmd.len > 1 && cmd.data[1] == 'b')); // no_rule (binom)
      if (cmd.data[0] == 'd') n->subkind = 1u;      // force display
      else if (cmd.data[0] == 't') n->subkind = 2u; // force text
      p->depth++;
      n->child = ek_mp_parse_arg(p);
      n->second = ek_mp_parse_arg(p);
      p->depth--;
      return n;
    }

    // Radicals: \sqrt[n]{x}
    if (sp_str_equal_cstr(cmd, "sqrt")) {
      ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_RADICAL);
      n->cls = EK_LATEX_ATOM_ORD;
      p->depth++;
      ek_mp_skip_ws(p);
      if (p->pos < p->len && p->src[p->pos] == '[') {
        p->pos++;
        n->second = ek_mp_parse_seq(p, EK_MP_STOP_BRACKET, NULL);
        if (!p->err) {
          if (p->pos < p->len && p->src[p->pos] == ']') p->pos++;
          else ek_mp_error(p, "unclosed '[' in \\sqrt");
        }
      }
      n->child = ek_mp_parse_arg(p);
      p->depth--;
      return n;
    }

    // Stretchy delimiters: \left L ... \right R
    if (sp_str_equal_cstr(cmd, "left")) {
      u32 lcp = 0, rcp = 0;
      if (!ek_mp_read_delim(p, &lcp)) return NULL;
      p->depth++;
      ek_latex_node_t *body = ek_mp_parse_seq(p, EK_MP_STOP_RIGHT, NULL);
      p->depth--;
      if (p->err) return NULL;
      if (!ek_mp_read_delim(p, &rcp)) return NULL;
      ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_DELIM);
      n->cls = EK_LATEX_ATOM_INNER;
      n->codepoint = lcp;
      n->codepoint2 = rcp;
      n->child = body;
      return n;
    }
    if (sp_str_equal_cstr(cmd, "middle")) {
      u32 mcp = 0;
      if (!ek_mp_read_delim(p, &mcp)) return NULL;
      ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_SIZED_DELIM);
      n->cls = EK_LATEX_ATOM_REL;
      n->codepoint = mcp;
      n->value = 1.4f;
      return n;
    }

    // Fixed-size delimiters: \big, \Big, \bigg, \Bigg (+ l/r/m variants)
    f32 big_h = 0.0f;
    if (sp_str_equal_cstr(cmd, "big") || sp_str_equal_cstr(cmd, "bigl") || sp_str_equal_cstr(cmd, "bigr") || sp_str_equal_cstr(cmd, "bigm")) big_h = 1.2f;
    else if (sp_str_equal_cstr(cmd, "Big") || sp_str_equal_cstr(cmd, "Bigl") || sp_str_equal_cstr(cmd, "Bigr") || sp_str_equal_cstr(cmd, "Bigm")) big_h = 1.8f;
    else if (sp_str_equal_cstr(cmd, "bigg") || sp_str_equal_cstr(cmd, "biggl") || sp_str_equal_cstr(cmd, "biggr") || sp_str_equal_cstr(cmd, "biggm")) big_h = 2.4f;
    else if (sp_str_equal_cstr(cmd, "Bigg") || sp_str_equal_cstr(cmd, "Biggl") || sp_str_equal_cstr(cmd, "Biggr") || sp_str_equal_cstr(cmd, "Biggm")) big_h = 3.0f;
    if (big_h > 0.0f) {
      u32 dcp = 0;
      if (!ek_mp_read_delim(p, &dcp)) return NULL;
      ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_SIZED_DELIM);
      c8 last = cmd.data[cmd.len - 1u];
      n->cls = last == 'l' ? EK_LATEX_ATOM_OPEN : (last == 'r' ? EK_LATEX_ATOM_CLOSE : (last == 'm' ? EK_LATEX_ATOM_REL : EK_LATEX_ATOM_ORD));
      n->codepoint = dcp;
      n->value = big_h;
      return n;
    }

    // Accents
    const struct { const char *name; u32 cp; bool stretchy; } accents[] = {
      { "hat",            0x0302, false }, { "widehat",        0x0302, true  },
      { "tilde",          0x0303, false }, { "widetilde",      0x0303, true  },
      { "bar",            0x0304, false }, { "vec",            0x20D7, false },
      { "overrightarrow", 0x20D7, true  }, { "dot",            0x0307, false },
      { "ddot",           0x0308, false }, { "acute",          0x0301, false },
      { "grave",          0x0300, false }, { "breve",          0x0306, false },
      { "check",          0x030C, false },
    };
    for (u32 i = 0; i < EK_ARRAY_COUNT(accents); i++) {
      if (sp_str_equal_cstr(cmd, accents[i].name)) {
        ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_ACCENT);
        n->cls = EK_LATEX_ATOM_ORD;
        n->codepoint = accents[i].cp;
        n->flag = accents[i].stretchy;
        p->depth++;
        n->child = ek_mp_parse_arg(p);
        p->depth--;
        return n;
      }
    }

    // Over/under bars, braces, overset, underset
    if (sp_str_equal_cstr(cmd, "overline") || sp_str_equal_cstr(cmd, "underline") ||
        sp_str_equal_cstr(cmd, "overbrace") || sp_str_equal_cstr(cmd, "underbrace")) {
      ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_OVERUNDER);
      n->cls = EK_LATEX_ATOM_ORD;
      if (sp_str_equal_cstr(cmd, "overline")) n->subkind = EK_LATEX_OU_OVERLINE;
      else if (sp_str_equal_cstr(cmd, "underline")) n->subkind = EK_LATEX_OU_UNDERLINE;
      else if (sp_str_equal_cstr(cmd, "overbrace")) { n->subkind = EK_LATEX_OU_OVERBRACE; n->cls = EK_LATEX_ATOM_OP; n->flag = true; }
      else { n->subkind = EK_LATEX_OU_UNDERBRACE; n->cls = EK_LATEX_ATOM_OP; n->flag = true; }
      p->depth++;
      n->child = ek_mp_parse_arg(p);
      p->depth--;
      return n;
    }
    if (sp_str_equal_cstr(cmd, "overset") || sp_str_equal_cstr(cmd, "underset") || sp_str_equal_cstr(cmd, "stackrel")) {
      ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_OVERUNDER);
      n->cls = EK_LATEX_ATOM_REL;
      n->subkind = sp_str_equal_cstr(cmd, "underset") ? EK_LATEX_OU_UNDERSET : EK_LATEX_OU_OVERSET;
      p->depth++;
      n->second = ek_mp_parse_arg(p); // annotation
      n->child = ek_mp_parse_arg(p);  // base
      p->depth--;
      return n;
    }

    // Style switches
    if (sp_str_equal_cstr(cmd, "displaystyle"))      { ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_STYLE); n->subkind = EK_LATEX_STYLE_D; return n; }
    if (sp_str_equal_cstr(cmd, "textstyle"))         { ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_STYLE); n->subkind = EK_LATEX_STYLE_T; return n; }
    if (sp_str_equal_cstr(cmd, "scriptstyle"))       { ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_STYLE); n->subkind = EK_LATEX_STYLE_S; return n; }
    if (sp_str_equal_cstr(cmd, "scriptscriptstyle")) { ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_STYLE); n->subkind = EK_LATEX_STYLE_SS; return n; }

    // Math font styles
    const struct { const char *name; ek_latex_font_variant_e v; } fonts[] = {
      { "mathrm", EK_LATEX_FONT_RM }, { "rm", EK_LATEX_FONT_RM },
      { "mathbf", EK_LATEX_FONT_BF }, { "bf", EK_LATEX_FONT_BF }, { "boldsymbol", EK_LATEX_FONT_BF }, { "bm", EK_LATEX_FONT_BF },
      { "mathit", EK_LATEX_FONT_IT },
      { "mathsf", EK_LATEX_FONT_SF },
      { "mathtt", EK_LATEX_FONT_TT },
      { "mathbb", EK_LATEX_FONT_BB },
      { "mathcal", EK_LATEX_FONT_CAL },
      { "mathfrak", EK_LATEX_FONT_FRAK },
      { "mathscr", EK_LATEX_FONT_SCR },
    };
    for (u32 i = 0; i < EK_ARRAY_COUNT(fonts); i++) {
      if (sp_str_equal_cstr(cmd, fonts[i].name)) {
        ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_FONT);
        n->subkind = (u8)fonts[i].v;
        p->depth++;
        n->child = ek_mp_parse_arg(p);
        p->depth--;
        return n;
      }
    }

    // \text{...} / \textrm{...} / \textbf{...}
    if (sp_str_equal_cstr(cmd, "text") || sp_str_equal_cstr(cmd, "textrm") || sp_str_equal_cstr(cmd, "textbf") ||
        sp_str_equal_cstr(cmd, "textit")) {
      sp_str_t txt = {0};
      if (!ek_mp_read_braced_text(p, &txt)) return NULL;
      ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_TEXT);
      n->cls = EK_LATEX_ATOM_ORD;
      n->text = txt;
      n->subkind = sp_str_equal_cstr(cmd, "textbf") ? EK_LATEX_FONT_BF
                 : (sp_str_equal_cstr(cmd, "textit") ? EK_LATEX_FONT_IT : EK_LATEX_FONT_TEXT);
      return n;
    }

    // \operatorname{name}
    if (sp_str_equal_cstr(cmd, "operatorname")) {
      ek_mp_skip_ws(p);
      bool star = false;
      if (p->pos < p->len && p->src[p->pos] == '*') { star = true; p->pos++; }
      sp_str_t txt = {0};
      if (!ek_mp_read_braced_text(p, &txt)) return NULL;
      ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_OP_WORD);
      n->cls = EK_LATEX_ATOM_OP;
      n->text = txt;
      n->flag = star;
      return n;
    }

    // \color{name} (switches colour for rest of current group) & \textcolor{name}{body}
    if (sp_str_equal_cstr(cmd, "textcolor")) {
      sp_str_t cname = {0};
      if (!ek_mp_read_braced_text(p, &cname)) return NULL;
      ek_color_t col = EK_WHITE;
      if (!ek_latex_parse_color(cname, &col)) { ek_mp_error(p, "unknown colour"); return NULL; }
      ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_COLOR);
      n->color = col;
      p->depth++;
      n->child = ek_mp_parse_arg(p);
      p->depth--;
      return n;
    }
    if (sp_str_equal_cstr(cmd, "color")) {
      sp_str_t cname = {0};
      if (!ek_mp_read_braced_text(p, &cname)) return NULL;
      ek_color_t col = EK_WHITE;
      if (!ek_latex_parse_color(cname, &col)) { ek_mp_error(p, "unknown colour"); return NULL; }
      ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_COLOR);
      n->color = col;
      n->flag = true; // group-scoped color switch
      return n;
    }

    // \ek{key}{body}: morph matching tag
    if (sp_str_equal_cstr(cmd, "ek")) {
      sp_str_t key = {0};
      if (!ek_mp_read_braced_text(p, &key)) return NULL;
      ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_TAG);
      n->tag = ek_latex_fnv1a(key);
      p->depth++;
      n->child = ek_mp_parse_arg(p);
      p->depth--;
      return n;
    }

    // \begin{env} ... \end{env}
    if (sp_str_equal_cstr(cmd, "begin")) {
      sp_str_t env = {0};
      if (!ek_mp_read_braced_text(p, &env)) return NULL;
      p->depth++;
      ek_latex_node_t *arr = ek_mp_parse_env(p, env);
      p->depth--;
      return arr;
    }

    // Named operator words (\sin, \cos, \lim, ...)
    for (u32 i = 0; i < EK_ARRAY_COUNT(EK_LATEX_FUNCS); i++) {
      if (sp_str_equal_cstr(cmd, EK_LATEX_FUNCS[i].name)) {
        ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_OP_WORD);
        n->cls = EK_LATEX_ATOM_OP;
        n->text = sp_cstr_as_str(EK_LATEX_FUNCS[i].name);
        n->flag = EK_LATEX_FUNCS[i].limits;
        return n;
      }
    }

    // Named symbols (Greek, ops, relations, arrows...)
    for (u32 i = 0; i < EK_ARRAY_COUNT(EK_LATEX_SYMS); i++) {
      if (sp_str_equal_cstr(cmd, EK_LATEX_SYMS[i].name)) {
        ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_SYMBOL);
        n->codepoint = EK_LATEX_SYMS[i].cp;
        n->cls = EK_LATEX_SYMS[i].cls;
        n->flag = EK_LATEX_SYMS[i].big_limits;
        return n;
      }
    }

    ek_mp_error(p, "unknown LaTeX command");
    return NULL;
  }

  // Ordinary character (ASCII or UTF-8)
  u32 cp = ek_mp_read_utf8(p);
  ek_latex_node_t *n = ek_mp_node(p, EK_LATEX_NODE_SYMBOL);
  n->codepoint = cp;
  switch (cp) {
    case '+': case '*': n->cls = EK_LATEX_ATOM_BIN; break;
    case '-': n->codepoint = 0x2212u; n->cls = EK_LATEX_ATOM_BIN; break; // true minus sign
    case '=': case '<': case '>': case ':': n->cls = EK_LATEX_ATOM_REL; break;
    case '(': case '[': n->cls = EK_LATEX_ATOM_OPEN; break;
    case ')': case ']': n->cls = EK_LATEX_ATOM_CLOSE; break;
    case ',': case ';': n->cls = EK_LATEX_ATOM_PUNCT; break;
    default: n->cls = EK_LATEX_ATOM_ORD; break;
  }
  return n;
}

static ek_latex_node_t *ek_mp_parse_arg(ek_latex_parser_t *p) {
  ek_latex_node_t *a = ek_mp_parse_atom(p);
  if (!a && !p->err) ek_mp_error(p, "missing argument");
  return a;
}

static ek_latex_node_t *ek_mp_parse_atom_with_scripts(ek_latex_parser_t *p) {
  ek_latex_node_t *base = ek_mp_parse_atom(p);
  if (!base || p->err) return base;

  ek_latex_limits_t lim = EK_LATEX_LIMITS_AUTO;
  ek_latex_node_t *sup = NULL;
  ek_latex_node_t *sub = NULL;

  for (;;) {
    ek_mp_skip_ws(p);
    if (p->pos >= p->len) break;
    if (ek_mp_peek_cmd(p, "limits")) { ek_mp_read_cmd(p); lim = EK_LATEX_LIMITS_ON; continue; }
    if (ek_mp_peek_cmd(p, "nolimits")) { ek_mp_read_cmd(p); lim = EK_LATEX_LIMITS_OFF; continue; }
    c8 c = p->src[p->pos];
    if (c == '\'') {
      // One or more primes become superscript \prime(s)
      ek_latex_node_t *prow = ek_mp_node(p, EK_LATEX_NODE_ROW);
      ek_latex_node_t **tail = &prow->child;
      while (p->pos < p->len && p->src[p->pos] == '\'') {
        p->pos++;
        ek_latex_node_t *pr = ek_mp_node(p, EK_LATEX_NODE_SYMBOL);
        pr->codepoint = 0x2032u;
        pr->cls = EK_LATEX_ATOM_ORD;
        *tail = pr;
        tail = &pr->next;
      }
      sup = prow;
      continue;
    }
    if (c == '^') {
      p->pos++;
      p->depth++;
      ek_latex_node_t *s = ek_mp_parse_arg(p);
      p->depth--;
      if (p->err) return NULL;
      if (!sup) {
        sup = s;
      } else {
        // Combine e.g. f'^2
        ek_latex_node_t *row = ek_mp_node(p, EK_LATEX_NODE_ROW);
        row->child = sup;
        ek_latex_node_t *last = sup;
        while (last->next) last = last->next;
        last->next = s;
        sup = row;
      }
      continue;
    }
    if (c == '_') {
      p->pos++;
      p->depth++;
      sub = ek_mp_parse_arg(p);
      p->depth--;
      if (p->err) return NULL;
      continue;
    }
    break;
  }

  if (!sup && !sub && lim == EK_LATEX_LIMITS_AUTO) return base;
  ek_latex_node_t *sc = ek_mp_node(p, EK_LATEX_NODE_SCRIPTS);
  sc->cls = base->cls;
  sc->child = base;
  sc->second = sup;
  sc->third = sub;
  sc->subkind = (u8)lim;
  sc->flag = base->flag;
  return sc;
}

static ek_latex_node_t *ek_mp_parse_seq(ek_latex_parser_t *p, ek_mp_stop_t stop, u32 *out_stop_hit) {
  ek_latex_node_t *row = ek_mp_node(p, EK_LATEX_NODE_ROW);
  ek_latex_node_t **tail = &row->child;
  if (out_stop_hit) *out_stop_hit = 0u;

  while (p->pos < p->len && !p->err) {
    ek_mp_skip_ws(p);
    if (p->pos >= p->len) break;
    c8 c = p->src[p->pos];
    if (stop == EK_MP_STOP_BRACE && c == '}') break;
    if (stop == EK_MP_STOP_BRACKET && c == ']') break;
    if (stop == EK_MP_STOP_RIGHT && ek_mp_peek_cmd(p, "right")) {
      ek_mp_read_cmd(p);
      if (out_stop_hit) *out_stop_hit = 1u;
      return row;
    }
    if (stop == EK_MP_STOP_ARRAY) {
      if (c == '&') { p->pos++; if (out_stop_hit) *out_stop_hit = 1u; return row; }
      if (ek_mp_peek_cmd(p, "\\")) { ek_mp_read_cmd(p); if (out_stop_hit) *out_stop_hit = 2u; return row; }
      if (ek_mp_peek_cmd(p, "end")) { ek_mp_read_cmd(p); if (out_stop_hit) *out_stop_hit = 3u; return row; }
    }
    if (c == '}' || c == '&') {
      ek_mp_error(p, c == '}' ? "unexpected '}'" : "unexpected '&' outside array");
      return NULL;
    }
    if (ek_mp_peek_cmd(p, "right") && stop != EK_MP_STOP_RIGHT) {
      ek_mp_error(p, "\\right without matching \\left");
      return NULL;
    }
    if (ek_mp_peek_cmd(p, "end") && stop != EK_MP_STOP_ARRAY) {
      ek_mp_error(p, "\\end without matching \\begin");
      return NULL;
    }
    if (c == '^' || c == '_') {
      // Allow leading script on an empty base (e.g. {}^{235}U)
      ek_latex_node_t *empty = ek_mp_node(p, EK_LATEX_NODE_ROW);
      ek_latex_node_t *sc = ek_mp_node(p, EK_LATEX_NODE_SCRIPTS);
      sc->child = empty;
      if (c == '^') { p->pos++; sc->second = ek_mp_parse_arg(p); }
      else          { p->pos++; sc->third  = ek_mp_parse_arg(p); }
      if (p->err) return NULL;
      *tail = sc;
      tail = &sc->next;
      continue;
    }
    ek_latex_node_t *atom = ek_mp_parse_atom_with_scripts(p);
    if (p->err) return NULL;
    if (!atom) break;
    *tail = atom;
    tail = &atom->next;
  }

  if (stop == EK_MP_STOP_RIGHT) {
    ek_mp_error(p, "missing \\right");
    return NULL;
  }
  return row;
}

ek_latex_node_t *ek_latex_parse(ek_arena_t *arena, sp_str_t tex, sp_str_t *out_error) {
  if (out_error) *out_error = (sp_str_t){0};
  ek_latex_parser_t p = { .arena = arena, .src = tex.data, .len = tex.len };
  ek_latex_node_t *root = ek_mp_parse_seq(&p, EK_MP_STOP_EOF, NULL);
  if (p.err) {
    if (out_error) *out_error = p.err_msg;
    return NULL;
  }
  return root;
}
