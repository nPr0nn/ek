// Sample 33's profiler: the GPU's time a step of the solvers, in the panel, and --bench, which runs every scene over
// the same frames and prints a table (--only NAME: some of them; on the web ?FL_BENCH=1 or NAME). For EK_HEADLESS=1: no vsync. The discrete GPU's clock
// follows its load, so compare numbers of one run, or repeat it. Included by main.c after its types.

static const char *const zone_names[Z_COUNT] = {
  "picture, UI", "tiles", "classify", "advect", "rhs", "pressure", "coarse", "project", "move", "bodies", "gas", "gas advect", "predict", "bins", "density",
  "forces", "view",
};

typedef struct {
  const char *name;
  u32 scene, method;
  s32 particles;
} bench_run_t;

static const bench_run_t bench_runs[] = {
  { "cave grid", SCENE_CAVE, METHOD_GRID, 0 },
  { "harbor", SCENE_HARBOR, METHOD_GRID, 0 },
  { "cave particles", SCENE_CAVE, METHOD_SPH, 0 },
  { "cave particles 32768", SCENE_CAVE, METHOD_SPH, 32768 },
  { "smoke", SCENE_SMOKE, METHOD_GRID, 0 },
  { "fire", SCENE_FIRE, METHOD_GRID, 0 },
  { "wind", SCENE_WIND, METHOD_GRID, 0 },
};
#define BENCH_FROM 60u // frames before a run's times count: the GPU's clock settles, the water falls
#define BENCH_TO 300u

typedef struct bench {
  sp_str_t only;
  u32 run, frame, count;
  f32 ms[Z_COUNT + 1][BENCH_TO]; // each frame's, the total last
  // What the solve left: each water cell's divergence x dt (the part of a cell squeezed in or out a substep), rms.
  ek_readback_t left;
  u32 sec_u, sec_v, lefts;
  f64 left_sum;
} bench_t;

static void zones_read(ek_t *e, f32 out[Z_COUNT]) {
  f32 rest = ek_stats(e).gpu_ms;
  for (u32 z = 1; z < Z_COUNT; z++) out[z] = ek_compute_zone_ms(e, z), rest -= out[z];
  out[0] = EK_MAX(rest, 0.0f);
}

static void profiler_panel(ek_t *e, ek_ui_t *ui, demo_t *s) {
  f32 now[Z_COUNT], sum = 0.0f;
  zones_read(e, now);
  for (u32 z = 0; z < Z_COUNT; z++) s->zone_ms[z] += (now[z] - s->zone_ms[z]) * 0.08f, sum += s->zone_ms[z];
  ek_ui_labelf(ui, "GPU {:.2} ms, {} substeps", sp_fmt_float((f64)sum), sp_fmt_int(demo_substeps(s, 1.0f / 60.0f)));
  for (u32 k = 1; k <= Z_COUNT; k++) {
    u32 z = k % Z_COUNT; // the picture last
    if (s->zone_ms[z] < 0.0005f) continue;
    ek_ui_labelf(ui, "{:.2} ms  {}", sp_fmt_float((f64)s->zone_ms[z]), sp_fmt_cstr(zone_names[z]));
    ek_ui_progress(ui, s->zone_ms[z] / EK_MAX(sum, 1e-3f));
  }
}

static bench_t *bench_create(ek_t *e) {
  bool on = false;
  sp_str_t only = {0};
  for (u32 i = 0; i < ek_arg_count(e); i++) {
    on |= sp_str_equal(ek_arg(e, i), sp_str_lit("--bench"));
    if (sp_str_equal(ek_arg(e, i), sp_str_lit("--only")) && i + 1u < ek_arg_count(e)) only = ek_arg(e, i + 1u);
  }
  sp_str_t env = ek_env(e, "FL_BENCH"); // a web page has no arguments: ?FL_BENCH=1, or a run's name
  if (env.len && !on) on = true, only = sp_str_equal(env, sp_str_lit("1")) ? only : env;
  if (!on) return NULL;
  bench_t *b = EK_PUSH(ek_arena(e), bench_t);
  b->only = only;
  return b;
}

static void bench_left(ek_t *e, demo_t *s) {
  bench_t *b = s->bench;
  if (s->method != METHOD_GRID) return;
  if (!b->left.v) {
    if (b->frame % 20u) return;
    b->left = ek_buffer_read(e, s->grid_buf, 0, (u64)s->grid_words * 4u);
    b->sec_u = s->sec_u[s->cu], b->sec_v = s->sec_v[s->cv];
    return;
  }
  ek_request_status_t st = ek_readback_status(e, b->left);
  if (st == EK_REQUEST_PENDING) return;
  ek_temp_t scratch = ek_scratch_begin(NULL);
  sp_mem_slice_t bytes = {0};
  if (st == EK_REQUEST_DONE && ek_readback_take_bytes(e, b->left, scratch.arena, &bytes) && bytes.len >= (u64)s->grid_words * 4u) {
    const f32 *g = (const f32 *)(void *)bytes.data;
    f64 sum = 0.0;
    u32 n = 0;
    for (u32 c = 0; c < FL_N; c++) {
      if (g[s->sec_class + c] < 0.5f) continue;
      u32 u = b->sec_u + c / FL_W * (FL_W + 1u) + c % FL_W, v = b->sec_v + c;
      f64 d = (f64)(g[u + 1u] - g[u] + g[v + FL_W] - g[v]);
      sum += d * d, n++;
    }
    if (n) b->left_sum += (f64)ek_sqrtf((f32)(sum / (f64)n)) / 60.0 / (f64)demo_substeps(s, 1.0f / 60.0f), b->lefts++;
  }
  ek_temp_end(scratch);
  b->left = (ek_readback_t){0};
}

// At a frame's start. False once every run is over.
static bool bench_begin(ek_t *e, demo_t *s) {
  bench_t *b = s->bench;
  const u32 count = sizeof(bench_runs) / sizeof(bench_runs[0]);
  while (b->run < count && b->only.len && !sp_str_contains(sp_cstr_as_str(bench_runs[b->run].name), b->only)) b->run++;
  if (b->run >= count) {
    FL_SAY(false, "bench done");
    ek_quit(e);
    return false;
  }
  const bench_run_t *r = &bench_runs[b->run];
  if (b->frame == 0u) {
    *b = (bench_t){ .only = b->only, .run = b->run };
    s->method = r->method;
    demo_load_scene(s, r->scene);
    s->method = r->method;
    if (r->particles) s->dam_particles = r->particles;
    s->panel = false;
  }
  return true;
}

// The time a quarter of the frames beat: an integrated GPU also draws the desktop, and a mean counts that.
static f64 bench_quartile(f32 *v, u32 n) {
  for (u32 i = 1; i < n; i++) {
    f32 x = v[i];
    u32 k = i;
    for (; k && v[k - 1u] > x; k--) v[k] = v[k - 1u];
    v[k] = x;
  }
  return n ? (f64)v[n / 4u] : 0.0;
}

static void bench_end(ek_t *e, demo_t *s) {
  bench_t *b = s->bench;
  if (b->frame >= BENCH_FROM) {
    f32 now[Z_COUNT];
    zones_read(e, now);
    for (u32 z = 0; z < Z_COUNT; z++) b->ms[z][b->count] = now[z];
    b->ms[Z_COUNT][b->count] = ek_stats(e).gpu_ms;
    if (b->count + 1u < BENCH_TO) b->count++;
  }
  bench_left(e, s);
  if (++b->frame < BENCH_TO || b->left.v) return;
  c8 line[600];
  u32 at = 0;
  f64 total = bench_quartile(b->ms[Z_COUNT], b->count), rest = total;
  for (u32 k = 1; k <= Z_COUNT; k++) {
    u32 z = k % Z_COUNT;
    f64 ms = z ? bench_quartile(b->ms[z], b->count) : EK_MAX(rest, 0.0); // the picture: what the steps leave
    rest -= ms;
    c8 part[60];
    FL_FMT(part, "  {} {:.2}", sp_fmt_cstr(zone_names[z]), sp_fmt_float(ms));
    for (u32 i = 0; ms >= 0.005 && part[i] && at + 1u < sizeof(line); i++) line[at++] = part[i];
  }
  line[at] = 0;
  FL_SAY(false, "{}: {:.2} ms, {} substeps, left {:.5}:{}", sp_fmt_cstr(bench_runs[b->run].name), sp_fmt_float(total),
         sp_fmt_int(demo_substeps(s, 1.0f / 60.0f)), sp_fmt_float(b->lefts ? b->left_sum / (f64)b->lefts : 0.0), sp_fmt_cstr(line));
  b->run++;
  b->frame = 0;
}
