// Sample 34's measurements (included by main.c): the panel's profiler, and two runs that quit when done:
//   34_radiance_cascades --bench   each solver at each spacing over a few scenes: the GPU's time a stage
//   34_radiance_cascades --check   their light against rays traced on the CPU, and a furnace; fails past the limits
//   --1px, --2px, --4px (one spacing), --quick (the first solver) make either shorter
// Both are for EK_HEADLESS=1 (no vsync). Change something in a solver, run both: faster is only better if it is as
// right. GPUs change their clock with their load: compare numbers of one run, or repeat it.

// A result: release builds leave EK_LOG_INFO out, and these are wanted there.
#define RC_SAY(bad, category, ...) ek_log_write((bad) ? EK_LOG_ERROR : EK_LOG_INFO, (category), __VA_ARGS__)

static const char *const zone_names[Z_COUNT] = {
  "", "distances, fog", "bounce, scattering", "cascades", "cells", "join", "arrive", "gather",
};

// The stages' times this frame, the rest of the GPU's (the picture, the UI) as zone 0.
static void zones_read(ek_t *e, f32 out[Z_COUNT]) {
  f32 rest = ek_stats(e).gpu_ms;
  for (u32 z = 1; z < Z_COUNT; z++) out[z] = ek_compute_zone_ms(e, z), rest -= out[z];
  out[0] = EK_MAX(rest, 0.0f);
}

static void profiler_frame(ek_t *e, demo_t *s) {
  f32 now[Z_COUNT];
  zones_read(e, now);
  for (u32 z = 0; z < Z_COUNT; z++) s->zone_ms[z] += (now[z] - s->zone_ms[z]) * 0.08f;
}

static void profiler_panel(ek_ui_t *ui, demo_t *s) {
  f32 sum = 0.0f;
  for (u32 z = 0; z < Z_COUNT; z++) sum += s->zone_ms[z];
  for (u32 k = 1; k <= Z_COUNT; k++) {
    u32 z = k % Z_COUNT; // the picture last
    if (s->zone_ms[z] < 0.0005f) continue;
    ek_ui_labelf(ui, "{:.2} ms  {}", sp_fmt_float((f64)s->zone_ms[z]), sp_fmt_cstr(z ? zone_names[z] : "picture, UI"));
    ek_ui_progress(ui, s->zone_ms[z] / EK_MAX(sum, 1e-3f));
  }
}

// ---------------------------------------------------------------------------
// The reference: rays traced through the objects themselves

#define REF_X 24u
#define REF_Y 14u
#define REF_N (REF_X * REF_Y)
#define REF_RAYS 4096u

typedef struct {
  const demo_t *s;
  ek_vec2_t at[REF_N];
  bool open[REF_N]; // clear of every surface
  f32 light[REF_N][3];
} reference_t;

static bool ref_solid(const obj_t *o) { return o->material != MAT_FILTER && o->material != MAT_FOG; }

static void ref_sky(const demo_t *s, ek_vec2_t d, f32 out[3]) {
  if (!s->sky) return;
  for (u32 c = 0; c < 3; c++) {
    out[c] = d.y > 0.0f ? s->ground : s->horizon[c] + (s->zenith[c] - s->horizon[c]) * ek_sqrtf(-d.y);
  }
  f32 sun = s->sun_angle * (EK_PI / 180.0f);
  if (d.x * ek_cosf(sun) + d.y * ek_sinf(sun) > ek_cosf(s->sun_radius * (EK_PI / 180.0f))) {
    for (u32 c = 0; c < 3; c++) out[c] += s->sun_color[c] * s->sun_power;
  }
}

static void ref_ray(const demo_t *s, ek_vec2_t p, ek_vec2_t d, f32 out[3]) {
  f32 tr[3] = { 1, 1, 1 };
  for (u32 step = 0; step < 4000; step++) {
    if (p.x < 0.0f || p.y < 0.0f || p.x >= (f32)RC_W || p.y >= (f32)RC_H) {
      f32 sky[3] = { 0 };
      ref_sky(s, d, sky);
      for (u32 c = 0; c < 3; c++) out[c] += tr[c] * sky[c];
      return;
    }
    f32 near_d = 1e9f, media = 1e9f, sigma = 0.0f, glow[3] = { 0 }, deepest = 0.0f;
    const obj_t *hit = NULL, *filter = NULL;
    for (u32 k = 0; k < s->count; k++) {
      const obj_t *o = &s->objs[k];
      f32 sd = obj_sdf(o, p);
      if (ref_solid(o)) {
        if (sd < near_d) near_d = sd, hit = o;
      } else {
        media = EK_MIN(media, ek_absf(sd));
        if (sd >= 0.0f) continue;
        if (o->material == MAT_FILTER) {
          if (sd < deepest) deepest = sd, filter = o;
          continue;
        }
        f32 edge = ek_clampf(-sd / EK_MAX(o->soft, 0.5f), 0.0f, 1.0f);
        f32 f = o->density * edge * edge * (3.0f - 2.0f * edge);
        sigma += f;
        media = EK_MIN(media, 1.0f);
        glow[0] += f * lin(o->color.r) * o->power, glow[1] += f * lin(o->color.g) * o->power, glow[2] += f * lin(o->color.b) * o->power;
      }
    }
    if (hit && near_d < 1e-3f) {
      if (hit->material != MAT_LIGHT || hit->off) return;
      f32 k = hit->power;
      if (hit->cone < 179.5f) {
        f32 cosc = ek_cosf(hit->cone * (EK_PI / 180.0f));
        f32 x = ek_clampf((-(d.x * hit->cs + d.y * hit->sn) - (cosc - 0.04f)) / 0.08f, 0.0f, 1.0f);
        k *= x * x * (3.0f - 2.0f * x);
      }
      const f32 c[3] = { lin(hit->color.r), lin(hit->color.g), lin(hit->color.b) };
      for (u32 i = 0; i < 3; i++) out[i] += tr[i] * c[i] * k;
      return;
    }
    f32 len = EK_MAX(EK_MIN(near_d, media), 0.02f);
    obj_gpu_t g = { 0 };
    if (filter) g = obj_pack(filter);
    for (u32 c = 0; c < 3; c++) {
      f32 clear = ek_exp2f(-(sigma + g.c[c]) * len * 1.44269504f);
      if (sigma > 0.0f) out[c] += tr[c] * glow[c] / sigma * (1.0f - clear); // where fogs meet, each by its density
      tr[c] *= clear;
    }
    if (EK_MAX(tr[0], EK_MAX(tr[1], tr[2])) < 1e-4f) return;
    p = v2_add(p, v2_scale(d, len));
  }
}

static void ref_point(void *ctx, u64 i) {
  reference_t *r = ctx;
  const demo_t *s = r->s;
  f32 cell = (f32)RC_W / (f32)REF_X;
  ek_vec2_t p = { ((f32)(i % REF_X) + 0.15f + 0.7f * ek_hash_rand_f32(7, i * 2u)) * cell,
                  ((f32)(i / REF_X) + 0.15f + 0.7f * ek_hash_rand_f32(7, i * 2u + 1u)) * ((f32)RC_H / (f32)REF_Y) };
  r->at[i] = p;
  r->open[i] = true;
  for (u32 k = 0; k < s->count; k++) {
    f32 sd = obj_sdf(&s->objs[k], p);
    if (s->objs[k].material == MAT_FOG ? false : ek_absf(sd) < 6.0f || sd < 0.0f) r->open[i] = false;
  }
  if (!r->open[i]) return;
  f32 sum[3] = { 0 };
  f32 turn = ek_hash_rand_f32(11, i);
  for (u32 k = 0; k < REF_RAYS; k++) {
    f32 a = ((f32)k + turn) * (2.0f * EK_PI / (f32)REF_RAYS);
    ref_ray(s, p, v2(ek_cosf(a), ek_sinf(a)), sum);
  }
  for (u32 c = 0; c < 3; c++) r->light[i][c] = sum[c] / (f32)REF_RAYS;
}

// ---------------------------------------------------------------------------
// The runs

typedef struct { u32 scene, solver, spacing; } run_t;

#define RUN_MAX 64u
#define RUN_SAMPLES 48u

typedef struct probe {
  bool check, failed;
  run_t runs[RUN_MAX];
  u32 count, at;
  u32 frame;          // of this run
  f32 warm, seconds;  // before the samples, over them
  f32 samples[Z_COUNT + 1][RUN_SAMPLES];
  u32 taken;
  ek_readback_t read;
  reference_t ref;
  u32 ref_scene;
} probe_t;

static probe_t *probe_create(ek_t *e) {
  bool bench = false, check = false, quick = false;
  s32 only = -1;
  for (u32 i = 0; i < ek_arg_count(e); i++) {
    bench |= sp_str_equal(ek_arg(e, i), sp_str_lit("--bench"));
    check |= sp_str_equal(ek_arg(e, i), sp_str_lit("--check"));
    quick |= sp_str_equal(ek_arg(e, i), sp_str_lit("--quick"));
    if (sp_str_equal(ek_arg(e, i), sp_str_lit("--1px"))) only = 0;
    if (sp_str_equal(ek_arg(e, i), sp_str_lit("--2px"))) only = 1;
    if (sp_str_equal(ek_arg(e, i), sp_str_lit("--4px"))) only = 2;
  }
  if (!bench && !check) return NULL;
  probe_t *p = EK_PUSH(ek_arena(e), probe_t);
  p->check = check;
  p->ref_scene = SCENE_ALL;
  static const u32 bench_scenes[4] = { SCENE_COLOURS, SCENE_ROOMS, SCENE_FOG, SCENE_SKYLINE };
  static const u32 check_scenes[6] = { SCENE_FURNACE, SCENE_COLOURS, SCENE_ROOMS, SCENE_GLASS, SCENE_FOG, SCENE_SKYLINE };
  u32 scenes = check ? 6u : 4u;
  for (u32 k = 0; k < scenes; k++) {
    for (u32 sp = 0; sp < (check ? 2u : 3u); sp++) {
      if (only >= 0 && sp != (u32)only) continue;
      for (u32 solver = 0; solver < (quick ? 1u : SOLVER_COUNT); solver++) {
        p->runs[p->count++] = (run_t){ check ? check_scenes[k] : bench_scenes[k], solver, sp };
      }
    }
  }
  return p;
}

// The best tenth's slowest: a GPU's clock moves with its load, and its fastest frames are the comparable ones.
static f32 best_tenth(f32 *v, u32 n) {
  for (u32 i = 1; i < n; i++) {
    f32 x = v[i];
    u32 j = i;
    for (; j > 0 && v[j - 1u] > x; j--) v[j] = v[j - 1u];
    v[j] = x;
  }
  return n ? v[n / 10u] : 0.0f;
}

static void probe_setup(demo_t *s, const run_t *r) {
  demo_load_scene(s, r->scene);
  s->solver = r->solver;
  s->spacing_choice = r->spacing;
  s->spacing_picked = true;
  s->animate = s->panel = s->caustics = false;
  s->view = VIEW_LIT;
  if (s->probe->check) {
    s->bounce = 0.0f; // straight light only, as the reference has it
    for (u32 k = 0; k < s->count; k++) s->objs[k].smoke = 0.0f;
  }
}

static void probe_score(demo_t *s, const f32 *light) {
  probe_t *p = s->probe;
  const run_t *r = &p->runs[p->at];
  u32 g = spacing_values[r->spacing], w = (RC_W + g - 1u) / g, h = (RC_H + g - 1u) / g;
  const char *solver = solver_names[r->solver];
  if (r->scene == SCENE_FURNACE) {
    f32 worst = 0.0f;
    u32 rim = (12u + g - 1u) / g; // the glowing edges themselves have the dark outside behind them
    for (u32 y = rim; y + rim < h; y++) {
      for (u32 x = rim; x + rim < w; x++) worst = EK_MAX(worst, ek_absf(light[(y * w + x) * 4u] - 0.7f) / 0.7f);
    }
    bool bad = !(worst < 0.01f);
    p->failed |= bad;
    RC_SAY(bad, "check", "furnace   {} px  {}: off by {:.3} % at most", sp_fmt_uint(g), sp_fmt_cstr(solver),
           sp_fmt_float((f64)worst * 100.0));
    return;
  }
  if (p->ref_scene != r->scene) {
    p->ref.s = s;
    ek_lane_assist(ref_point, &p->ref, REF_N);
    p->ref_scene = r->scene;
  }
  f64 sum = 0, err2 = 0, bias = 0;
  u32 n = 0;
  for (u32 i = 0; i < REF_N; i++) {
    if (!p->ref.open[i]) continue;
    f32 x = ek_clampf(p->ref.at[i].x / (f32)g - 0.5f, 0.0f, (f32)(w - 1u)), y = ek_clampf(p->ref.at[i].y / (f32)g - 0.5f, 0.0f, (f32)(h - 1u));
    u32 x0 = EK_MIN((u32)x, w - 2u), y0 = EK_MIN((u32)y, h - 2u);
    f32 fx = x - (f32)x0, fy = y - (f32)y0;
    const f32 *q = &light[(y0 * w + x0) * 4u];
    for (u32 c = 0; c < 3; c++) {
      f32 got = (q[c] * (1.0f - fx) + q[4u + c] * fx) * (1.0f - fy) + (q[w * 4u + c] * (1.0f - fx) + q[w * 4u + 4u + c] * fx) * fy;
      f64 d = (f64)got - (f64)p->ref.light[i][c];
      sum += (f64)p->ref.light[i][c];
      err2 += d * d;
      bias += d;
      n++;
    }
  }
  f64 mean = sum / (f64)EK_MAX(n, 1u);
  f64 rms = (f64)ek_sqrtf((f32)(err2 / (f64)EK_MAX(n, 1u))) / mean;
  bool bad = !(rms < 0.2);
  p->failed |= bad;
  RC_SAY(bad, "check", "{} {} px  {}: rms error {:.2} %, bias {:.2} % of the mean light", sp_fmt_cstr(scene_names[r->scene]),
         sp_fmt_uint(g), sp_fmt_cstr(solver), sp_fmt_float(rms * 100.0), sp_fmt_float(bias / (f64)EK_MAX(n, 1u) / mean * 100.0));
}

// Before the frame: the next run's settings, or the end.
static void probe_begin(ek_t *e, demo_t *s) {
  probe_t *p = s->probe;
  if (p->at >= p->count) {
    RC_SAY(p->failed, p->check ? "check" : "bench", "{}", sp_fmt_cstr(p->failed ? "FAILED" : "done"));
    ek_quit(e);
    return;
  }
  if (p->frame == 0) probe_setup(s, &p->runs[p->at]);
}

// Inside the frame, after the light.
static void probe_end(ek_t *e, demo_t *s) {
  probe_t *p = s->probe;
  if (p->at >= p->count || !s->lit) return; // only frames the GPU took count
  p->frame++;
  if (p->check) {
    u32 g = spacing_values[p->runs[p->at].spacing];
    u64 size = (u64)((RC_W + g - 1u) / g) * ((RC_H + g - 1u) / g) * 16u;
    if (p->frame < 6u) return;
    if (!p->read.v) {
      p->read = ek_buffer_read(e, s->light_buf, 0, size);
      return;
    }
    ek_request_status_t status = ek_readback_status(e, p->read);
    if (status == EK_REQUEST_PENDING) return;
    ek_temp_t t = ek_scratch_begin(NULL);
    sp_mem_slice_t bytes = { 0 };
    if (ek_readback_take_bytes(e, p->read, t.arena, &bytes) && bytes.len >= size) {
      probe_score(s, (const f32 *)(const void *)bytes.data);
    } else {
      p->failed = true;
      EK_LOG(EK_LOG_ERROR, "check", "the light didn't come back");
    }
    ek_temp_end(t);
    p->read = (ek_readback_t){ 0 };
  } else {
    // The times are a few frames old, and the clock takes a moment to rise.
    p->warm += ek_frame_dt(e);
    if (p->frame < 12u || (p->warm < 0.35f && p->frame < 400u)) return;
    p->seconds += ek_frame_dt(e);
    f32 now[Z_COUNT];
    zones_read(e, now);
    for (u32 z = 0; z < Z_COUNT; z++) p->samples[z][p->taken] = now[z];
    p->samples[Z_COUNT][p->taken++] = ek_stats(e).gpu_ms;
    if (p->taken < RUN_SAMPLES && (p->seconds < 1.0f || p->taken < 5u)) return;
    const run_t *r = &p->runs[p->at];
    f32 m[Z_COUNT + 1];
    for (u32 z = 0; z <= Z_COUNT; z++) m[z] = best_tenth(p->samples[z], p->taken);
    f32 light = 0.0f;
    for (u32 z = 1; z < Z_COUNT; z++) light += m[z];
    RC_SAY(false, "bench", "{} {} px  {}: light {:.2} ms (scene {:.2} emit {:.2} cascades {:.2} cells {:.2} join {:.2} arrive {:.2} gather {:.2}), frame {:.2}",
           sp_fmt_cstr(scene_names[r->scene]), sp_fmt_uint(spacing_values[r->spacing]), sp_fmt_cstr(solver_names[r->solver]),
           sp_fmt_float((f64)light), sp_fmt_float((f64)m[Z_SCENE]), sp_fmt_float((f64)m[Z_EMIT]), sp_fmt_float((f64)m[Z_CASCADES]),
           sp_fmt_float((f64)m[Z_CELLS]), sp_fmt_float((f64)m[Z_JOIN]), sp_fmt_float((f64)m[Z_ARRIVE]), sp_fmt_float((f64)m[Z_GATHER]),
           sp_fmt_float((f64)m[Z_COUNT]));
  }
  p->at++;
  p->frame = p->taken = 0;
  p->warm = p->seconds = 0.0f;
}
