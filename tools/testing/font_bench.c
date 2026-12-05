// The font reader's benchmark: for each font, the time to open it, map every codepoint, read every glyph's metrics
// and build every glyph's outline (through the calls the text service makes, best of several runs), and hashes of
// what the reader (ek_ttf) answers, to see that a change keeps them. Build it with ./build tools (-O2).
//
//   out/tools/font_bench [runs] [font ...]     (default: ek's fonts and the Twemoji test font)
#define EK_BASE_ONLY
#include "ek_engine.c"

static const c8 *const bench_fonts[] = {
  "ek/_vendors/fonts/NotoSans-Regular.ttf",
  "ek/_vendors/fonts/NotoSans-Bold.ttf",
  "ek/_vendors/fonts/NotoSansMono-Regular.ttf",
  "ek/_vendors/fonts/NotoSansArabic-Regular.ttf",
  "ek/_vendors/fonts/NotoSansDevanagari-Regular.ttf",
  "ek/_vendors/fonts/latinmodern-math.otf",
  "tests/data/twemoji/Twemoji.Mozilla.ttf",
};

static f64 bench_ms(u64 ns) {
  return (f64)ns / 1e6;
}

typedef struct {
  u64 font, cmap, metrics, boxes, shapes, kern, names, svg;
  u32 mapped, vertices, kern_pairs, svgs;
} bench_digest_t;

static void bench_fnv(u64 *h, const void *p, u64 n) {
  const u8 *b = p;
  for (u64 i = 0; i < n; i++) *h = (*h ^ b[i]) * 0x100000001B3ull;
}

static void bench_digest(sp_mem_slice_t file, ek_arena_t *arena, bench_digest_t *d) {
  const u64 basis = 0xCBF29CE484222325ull;
  *d = (bench_digest_t){ basis, basis, basis, basis, basis, basis, basis, basis, 0, 0, 0, 0 };
  ek_ttf_t f;
  if (ek_ttf_open(&f, file, 0) != EK_OK) return;
  ek_ttf_metrics_t m;
  ek_ttf_metrics(&f, &m);
  const s32 fields[] = { // one by one: the struct's padding isn't part of the answer
    m.ascent, m.descent, m.line_gap, m.has_typo, m.typo_ascent, m.typo_descent, m.typo_line_gap, m.win_ascent,
    m.win_descent, m.x_height, m.cap_height, m.has_vertical, m.vert_ascent, m.vert_descent, m.vert_line_gap, m.x0, m.y0,
    m.x1, m.y1, m.has_underline, m.underline_position, m.underline_thickness, m.strikeout_position, m.strikeout_size,
  };
  bench_fnv(&d->font, fields, sizeof(fields));
  bench_fnv(&d->font, &f.glyph_count, sizeof(f.glyph_count));
  for (u32 cp = 0; cp <= 0x10FFFFu; cp++) {
    u32 g = ek_ttf_glyph(&f, cp);
    if (!g) continue;
    bench_fnv(&d->cmap, &cp, 4), bench_fnv(&d->cmap, &g, 4);
    d->mapped++;
  }
  for (u32 g = 0; g < f.glyph_count; g++) {
    f32 v[4];
    ek_ttf_hmetrics(&f, g, &v[0], &v[1]);
    ek_ttf_vmetrics(&f, g, &v[2], &v[3]);
    bench_fnv(&d->metrics, v, sizeof(v));
    ek_ttf_box_t box;
    bool has = ek_ttf_glyph_box(&f, g, &box);
    bench_fnv(&d->boxes, &has, 1), bench_fnv(&d->boxes, &box, sizeof(box));
    ek_temp_t t = ek_temp_begin(arena);
    ek_ttf_outline_t o;
    ek_err_t err = ek_ttf_outline(&f, g, arena, &o);
    bench_fnv(&d->shapes, &err, sizeof(err)), bench_fnv(&d->shapes, &o.count, 4);
    bench_fnv(&d->shapes, o.v, (u64)o.count * sizeof(ek_ttf_vertex_t));
    d->vertices += o.count;
    ek_temp_end(t);
    sp_mem_slice_t svg = ek_ttf_svg(&f, g);
    if (svg.len) {
      bench_fnv(&d->svg, &g, 4), bench_fnv(&d->svg, svg.data, svg.len);
      d->svgs++;
    }
  }
  u32 pairs = ek_ttf_kern_table(&f, NULL, 0);
  bench_fnv(&d->kern, &pairs, 4);
  u32 set[600], n = 0;
  for (u32 cp = 0x20; cp < 0x250 && n < 600; cp++) {
    u32 g = ek_ttf_glyph(&f, cp);
    if (g) set[n++] = g;
  }
  for (u32 i = 0; i < n; i++) {
    for (u32 j = 0; j < n; j++) {
      s32 k = ek_ttf_kern(&f, set[i], set[j]);
      if (!k) continue;
      bench_fnv(&d->kern, &set[i], 4), bench_fnv(&d->kern, &set[j], 4), bench_fnv(&d->kern, &k, 4);
      d->kern_pairs++;
    }
  }
  u32 names = ek_ttf_name_count(&f);
  for (u32 i = 0; i < names; i++) {
    ek_ttf_name_t r = ek_ttf_name_at(&f, i);
    sp_mem_slice_t s = ek_ttf_name(&f, r.platform, r.encoding, r.language, r.name_id);
    bench_fnv(&d->names, &r, sizeof(r)), bench_fnv(&d->names, s.data, s.len);
  }
  c8 full[256];
  u32 len = ek_ttf_name_default(&f, full, sizeof(full));
  bench_fnv(&d->names, full, len);
}

static void bench_font(ek_arena_t *arena, const c8 *path, u32 runs) {
  ek_temp_t t = ek_temp_begin(arena);
  sp_mem_slice_t file;
  if (ek_platform_file_read(NULL, arena, sp_cstr_as_str(path), &file) != EK_OK) {
    sp_log("{}: can't read it", sp_fmt_cstr(path));
    ek_temp_end(t);
    return;
  }
  u64 open = UINT64_MAX, cmap = UINT64_MAX, metrics = UINT64_MAX, outlines = UINT64_MAX, outline_bytes = 0;
  ek_font_info_t info = { 0 };
  for (u32 r = 0; r < runs; r++) {
    ek_temp_t run = ek_temp_begin(arena);
    u64 t0 = ek_platform_time_ns();
    ek_tt_font_t *f = ek_tt_open(arena, file.data, file.len, &info);
    u64 t1 = ek_platform_time_ns();
    if (!f) {
      sp_log("{}: doesn't open", sp_fmt_cstr(path));
      ek_temp_end(run);
      break;
    }
    u32 mapped = 0;
    for (u32 cp = 0; cp <= 0x10FFFFu; cp++) mapped += ek_tt_glyph_index(f, cp) != 0;
    u64 t2 = ek_platform_time_ns();
    f32 sum = 0.0f;
    for (u32 g = 0; g < info.glyph_count; g++) {
      ek_glyph_metrics_t m;
      ek_tt_glyph_metrics(f, g, &m);
      sum += m.advance + m.x1;
    }
    u64 t3 = ek_platform_time_ns();
    u64 before = ek_arena_pos(arena);
    for (u32 g = 0; g < info.glyph_count; g++) {
      ek_glyph_outline_t o;
      ek_tt_outline(f, g, arena, &o);
    }
    u64 t4 = ek_platform_time_ns();
    outline_bytes = ek_arena_pos(arena) - before;
    open = EK_MIN(open, t1 - t0);
    cmap = EK_MIN(cmap, t2 - t1);
    metrics = EK_MIN(metrics, t3 - t2);
    outlines = EK_MIN(outlines, t4 - t3);
    (void)mapped, (void)sum;
    ek_temp_end(run);
  }
  bench_digest_t d;
  bench_digest(file, arena, &d);
  sp_log("{} ({} glyphs, {} mapped, {} vertices): open {} ms, cmap {} ms, metrics {} ms, outlines {} ms ({} bytes)",
         sp_fmt_cstr(path), sp_fmt_uint(info.glyph_count), sp_fmt_uint(d.mapped), sp_fmt_uint(d.vertices),
         sp_fmt_float(bench_ms(open)), sp_fmt_float(bench_ms(cmap)), sp_fmt_float(bench_ms(metrics)),
         sp_fmt_float(bench_ms(outlines)), sp_fmt_uint(outline_bytes));
  sp_log("  digest: font {} cmap {} metrics {} boxes {} shapes {} kern {} ({} pairs) names {} svg {} ({})",
         sp_fmt_uint(d.font), sp_fmt_uint(d.cmap), sp_fmt_uint(d.metrics), sp_fmt_uint(d.boxes), sp_fmt_uint(d.shapes),
         sp_fmt_uint(d.kern), sp_fmt_uint(d.kern_pairs), sp_fmt_uint(d.names), sp_fmt_uint(d.svg), sp_fmt_uint(d.svgs));
  ek_temp_end(t);
}

int main(int argc, char **argv) {
  ek_arena_t *arena = ek_arena_create(EK_GB(4));
  ek_lane_group_t *one = ek_lane_group_create(arena, 1);
  ek_lane_enter(ek_lane_group_ctx(one, 0));
  u32 runs = argc > 1 ? (u32)sp_parse_u64(sp_cstr_as_str(argv[1])) : 5u;
  if (!runs) runs = 5;
  if (argc > 2) {
    for (s32 i = 2; i < argc; i++) bench_font(arena, argv[i], runs);
  } else {
    for (u32 i = 0; i < EK_ARRAY_COUNT(bench_fonts); i++) bench_font(arena, bench_fonts[i], runs);
  }
  ek_lane_enter(NULL);
  ek_lane_group_destroy(one);
  ek_arena_destroy(arena);
  return 0;
}
