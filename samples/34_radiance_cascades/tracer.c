// Sample 34's caustics (included by main.c): a photon tracer on the lanes for the light that radiance cascades can't
// carry, because it bends or bounces: through glass (Snell's law, Fresnel, dispersion) and off mirrors. Only paths with
// at least one such event are traced; straight light is the cascades'. Each path leaves its length in the cells along
// it, weighted so the sum is fluence in the cascades' units.
//
// Photons from lights are aimed at each glass or mirror object (a cone over its bounding circle, from the light's
// centre) and dropped unless that object is the first glass or mirror they meet: then every direction is counted
// exactly once, by the object it really hits first. Lasers shoot from their muzzle and leave light from the start.
//
// The work is 16 chunks, each with its own grid, summed afterwards: the result is the same on any lane count. A chunk
// takes every 16th photon, so each gets its share of the costly ones (a ring mirror's dozen bounces).

#define TR_CELL 2.0f // px a cell
#define TR_W ((u32)(RC_W / 2))
#define TR_H ((u32)(RC_H / 2))
#define TR_CELLS (TR_W * TR_H)
#define TR_CHUNKS 16u
#define TR_TILE 16u // cells a side: chunks clear and sum only the tiles their photons crossed
#define TR_TILES_X ((TR_W + TR_TILE - 1u) / TR_TILE)
#define TR_TILES_Y ((TR_H + TR_TILE - 1u) / TR_TILE)
#define TR_TILES (TR_TILES_X * TR_TILES_Y)
#define TR_MAX_PAIRS 128u
#define TR_EVENTS 40u
#define TR_LAMBDA_LO 400.0f
#define TR_LAMBDA_HI 700.0f
#define TR_SPECTRUM 301u // a step a nanometre

typedef struct {
  u16 emitter;
  s16 target;   // -1: a laser (no target)
  f32 aim;      // the direction to the target (radians)
  f32 half;     // the cone's half angle
  f32 weight;   // a photon's share of the light (times the emitter's colour)
  u32 first;    // the first photon's index
  u32 count;
} tr_pair_t;

typedef struct {
  const obj_t *objs;
  u32 count;
  f32 bound[RC_MAX_OBJS];
  tr_pair_t pairs[TR_MAX_PAIRS];
  u32 pair_count, photons, seed;
  f32 *grids;     // TR_CHUNKS x TR_CELLS x 3
  u8 *touched;    // TR_CHUNKS x TR_TILES: the tiles each chunk's photons crossed this frame
  f32 *history;   // TR_CELLS x 3: the average over frames
  f32 *upload;    // TR_CELLS x 4: what the GPU gets
  f32 blend;      // this frame's weight in the average
  const f32 (*spectrum)[3];
} tracer_t;

// The CIE 1931 observer (Wyman, Sloan and Shirley's multi-lobe fit), to linear sRGB, clipped; then each channel
// scaled so the spectrum's mean is white.
static f32 tr_lobe(f32 x, f32 mu, f32 s1, f32 s2) {
  f32 t = (x - mu) / (x < mu ? s1 : s2);
  return ek_exp2f(-0.5f * t * t * 1.44269504f);
}

static void tr_spectrum_init(f32 (*out)[3]) {
  f32 sum[3] = { 0 };
  u32 n = TR_SPECTRUM;
  for (u32 i = 0; i < n; i++) {
    f32 l = TR_LAMBDA_LO + (f32)i;
    f32 x = 1.056f * tr_lobe(l, 599.8f, 37.9f, 31.0f) + 0.362f * tr_lobe(l, 442.0f, 16.0f, 26.7f) -
            0.065f * tr_lobe(l, 501.1f, 20.4f, 26.2f);
    f32 y = 0.821f * tr_lobe(l, 568.8f, 46.9f, 40.5f) + 0.286f * tr_lobe(l, 530.9f, 16.3f, 31.1f);
    f32 z = 1.217f * tr_lobe(l, 437.0f, 11.8f, 36.0f) + 0.681f * tr_lobe(l, 459.0f, 26.0f, 13.8f);
    out[i][0] = EK_MAX(3.2406f * x - 1.5372f * y - 0.4986f * z, 0.0f);
    out[i][1] = EK_MAX(-0.9689f * x + 1.8758f * y + 0.0415f * z, 0.0f);
    out[i][2] = EK_MAX(0.0557f * x - 0.2040f * y + 1.0570f * z, 0.0f);
    for (u32 c = 0; c < 3; c++) sum[c] += out[i][c];
  }
  for (u32 i = 0; i < n; i++) {
    for (u32 c = 0; c < 3; c++) out[i][c] *= (f32)n / EK_MAX(sum[c], 1e-6f);
  }
}

static bool tr_specular(const obj_t *o) {
  return o->material == MAT_GLASS || o->material == MAT_MIRROR || o->material == MAT_SPLITTER;
}

// The pairs of emitters and targets, each with its share of the frame's photons.
static void tr_plan(tracer_t *t, u32 photons) {
  t->pair_count = 0;
  for (u32 i = 0; i < t->count; i++) t->bound[i] = obj_bound(&t->objs[i]);
  for (u32 e = 0; e < t->count; e++) {
    const obj_t *em = &t->objs[e];
    if (em->off || em->power <= 0.0f) continue;
    f32 bright = EK_MAX(lin(em->color.r), EK_MAX(lin(em->color.g), lin(em->color.b))) * em->power;
    if (bright <= 0.0f) continue;
    if (em->material == MAT_LASER && t->pair_count < TR_MAX_PAIRS) {
      t->pairs[t->pair_count++] = (tr_pair_t){ .emitter = (u16)e, .target = -1, .aim = em->angle };
      continue;
    }
    if (em->material != MAT_LIGHT) continue;
    f32 r = em->size[0];
    for (u32 k = 0; k < t->count && t->pair_count < TR_MAX_PAIRS; k++) {
      const obj_t *tg = &t->objs[k];
      if (!tr_specular(tg)) continue;
      f32 dx = tg->x - em->x, dy = tg->y - em->y;
      f32 d = ek_sqrtf(dx * dx + dy * dy), reach = t->bound[k] + r;
      f32 half = d <= reach ? EK_PI : ek_asinf(reach / d);
      f32 aim = ek_atan2f(dy, dx);
      if (em->cone < 179.5f) {
        // A spot that can't see the target at all.
        f32 off = aim - em->angle;
        off -= 2.0f * EK_PI * ek_floorf(off / (2.0f * EK_PI) + 0.5f);
        if (ek_absf(off) > em->cone * (EK_PI / 180.0f) + half + 0.05f) continue;
      }
      t->pairs[t->pair_count++] = (tr_pair_t){ .emitter = (u16)e, .target = (s16)k, .aim = aim, .half = half };
    }
  }
  // Every pair the same share, so each caustic is as clean as the others.
  u32 at = 0;
  for (u32 p = 0; p < t->pair_count; p++) {
    tr_pair_t *pr = &t->pairs[p];
    const obj_t *em = &t->objs[pr->emitter];
    u32 n = EK_MAX(photons / EK_MAX(t->pair_count, 1u), 256u);
    pr->first = at;
    pr->count = n;
    at += n;
    if (pr->target < 0) {
      // A laser: fluence `power` across `beam` px.
      pr->weight = em->power * em->beam / (f32)n;
    } else {
      // A lamp of radius r and radiance L carries 2 r L in flatland (the cascades' fluence L r / (pi d) at d);
      // the cone is half / pi of its directions.
      pr->weight = 2.0f * em->size[0] * em->power * (pr->half / EK_PI) / (f32)n;
    }
  }
  t->photons = at;
}

// A path's length into the cells along it, clipped to the world.
static void tr_deposit(f32 *grid, u8 *touched, ek_vec2_t a, ek_vec2_t b, const f32 c[3], f32 phase) {
  // Clip (Liang-Barsky).
  f32 t0 = 0.0f, t1 = 1.0f;
  f32 dx = b.x - a.x, dy = b.y - a.y;
  f32 p[4] = { -dx, dx, -dy, dy }, q[4] = { a.x, (f32)RC_W - a.x, a.y, (f32)RC_H - a.y };
  for (u32 k = 0; k < 4; k++) {
    if (p[k] == 0.0f) {
      if (q[k] < 0.0f) return;
      continue;
    }
    f32 r = q[k] / p[k];
    if (p[k] < 0.0f) t0 = EK_MAX(t0, r);
    else t1 = EK_MIN(t1, r);
  }
  if (t0 >= t1) return;
  ek_vec2_t s = v2(a.x + dx * t0, a.y + dy * t0), e = v2(a.x + dx * t1, a.y + dy * t1);
  f32 len = ek_sqrtf((e.x - s.x) * (e.x - s.x) + (e.y - s.y) * (e.y - s.y)); // px
  if (len < 1e-6f) return;
  // Steps of one cell along the path, each leaving its length in the cell its middle is in (from where the photon's
  // `phase` puts the first): cheaper than visiting every cell crossed exactly, and the same on average.
  f32 cells = len / TR_CELL;
  u32 steps = (u32)ek_ceilf(cells);
  f32 step = cells / (f32)steps;
  f32 k = step * TR_CELL / (TR_CELL * TR_CELL); // fluence a step leaves: its length (px) over a cell's area
  f32 v[3] = { c[0] * k, c[1] * k, c[2] * k };
  f32 gx = s.x / TR_CELL, gy = s.y / TR_CELL;
  f32 dx_c = (e.x - s.x) / TR_CELL / (f32)steps, dy_c = (e.y - s.y) / TR_CELL / (f32)steps;
  gx += dx_c * phase, gy += dy_c * phase;
  for (u32 i = 0; i < steps; i++, gx += dx_c, gy += dy_c) {
    u32 ix = EK_MIN((u32)gx, TR_W - 1u), iy = EK_MIN((u32)gy, TR_H - 1u);
    f32 *cell = &grid[(iy * TR_W + ix) * 3u];
    cell[0] += v[0];
    cell[1] += v[1];
    cell[2] += v[2];
    touched[(iy / TR_TILE) * TR_TILES_X + ix / TR_TILE] = 1u;
  }
}

static f32 sl_fract(f32 x) { return x - ek_floorf(x); }

static ek_vec2_t tr_reflect(ek_vec2_t d, ek_vec2_t n) { return v2_sub(d, v2_scale(n, 2.0f * v2_dot(d, n))); }

// Through a surface from index n1 into n2 (nf faces the ray): reflected or refracted, by chance. True when it went
// through. Reflecting is picked at least 1 time in 5, its weight scaled down to match (Fresnel's few percent would
// otherwise come as rare photons at full strength: bright stray lines); *weight takes the correction.
static bool tr_fresnel(ek_vec2_t *d, ek_vec2_t nf, f32 n1, f32 n2, f32 u, f32 *weight) {
  f32 cosi = -v2_dot(*d, nf), eta = n1 / n2;
  f32 sin2t = eta * eta * (1.0f - cosi * cosi);
  *weight = 1.0f;
  if (sin2t >= 1.0f) { // total internal reflection
    *d = tr_reflect(*d, nf);
    return false;
  }
  f32 cost = ek_sqrtf(1.0f - sin2t);
  f32 rs = (n1 * cosi - n2 * cost) / (n1 * cosi + n2 * cost);
  f32 rp = (n1 * cost - n2 * cosi) / (n1 * cost + n2 * cosi);
  f32 r = 0.5f * (rs * rs + rp * rp), odds = EK_MAX(r, 0.2f);
  if (u < odds) {
    *d = tr_reflect(*d, nf);
    *weight = r / odds;
    return false;
  }
  *weight = (1.0f - r) / EK_MAX(1.0f - odds, 1e-6f);
  *d = v2_add(v2_scale(*d, eta), v2_scale(nf, eta * cosi - cost));
  f32 l = v2_len(*d);
  *d = v2_scale(*d, 1.0f / EK_MAX(l, 1e-9f));
  return true;
}

// The glass's index at a wavelength (Cauchy: n(l) = n_D + B (1/l^2 - 1/589.3^2), l in um); 0: no wavelength picked.
static f32 tr_ior(const obj_t *g, f32 lambda) {
  if (lambda <= 0.0f || g->dispersion <= 0.0f) return g->ior;
  f32 um = lambda * 0.001f;
  return g->ior + g->dispersion * (1.0f / (um * um) - 1.0f / (0.5893f * 0.5893f));
}

// The first object the ray enters after t > 0 (but skip), or -1.
static s32 tr_nearest(const tracer_t *t, ek_vec2_t o, ek_vec2_t d, s32 skip, f32 *t_hit, ek_vec2_t *n) {
  s32 best = -1;
  f32 best_t = 1e30f;
  for (u32 k = 0; k < t->count; k++) {
    if ((s32)k == skip) continue;
    const obj_t *ob = &t->objs[k];
    if (ob->material == MAT_FOG) continue; // it dims the straight light only: bent light passes
    // The bounding circle first.
    f32 cx = ob->x - o.x, cy = ob->y - o.y, r = t->bound[k];
    f32 along = cx * d.x + cy * d.y;
    f32 across2 = cx * cx + cy * cy - along * along;
    if (across2 > r * r || along + r < 0.0f || along - r > best_t) continue;
    span_t sp;
    if (!obj_span(ob, o, d, &sp)) continue;
    if (sp.t_in > 1e-3f && sp.t_in < best_t) {
      best_t = sp.t_in;
      best = (s32)k;
      *n = sp.n_in;
    }
  }
  *t_hit = best_t;
  return best;
}

// How far the ray goes before it leaves the world.
static f32 tr_world_exit(ek_vec2_t o, ek_vec2_t d) {
  f32 tx = d.x > 0.0f ? ((f32)RC_W - o.x) / d.x : (d.x < 0.0f ? -o.x / d.x : 1e30f);
  f32 ty = d.y > 0.0f ? ((f32)RC_H - o.y) / d.y : (d.y < 0.0f ? -o.y / d.y : 1e30f);
  return EK_MAX(EK_MIN(tx, ty), 0.0f);
}

static void tr_photon(const tracer_t *t, u32 g, f32 *grid, u8 *touched) {
  // Which pair it belongs to.
  u32 lo = 0, hi = t->pair_count;
  while (hi - lo > 1u) {
    u32 mid = (lo + hi) / 2u;
    if (t->pairs[mid].first <= g) lo = mid;
    else hi = mid;
  }
  const tr_pair_t *pr = &t->pairs[lo];
  const obj_t *em = &t->objs[pr->emitter];
  u64 seed = t->seed;
  u64 rnd = (u64)g * 64u;
  f32 c[3] = { lin(em->color.r) * pr->weight, lin(em->color.g) * pr->weight, lin(em->color.b) * pr->weight };
  ek_vec2_t o, d;
  bool deposit;
  // Narrow lasers spread their photons evenly across the beam and (golden ratio steps) over the spectrum, with a fresh
  // offset each frame: a clean rainbow from few photons. Wide beams take random places: evenly spaced lines would beat
  // against the grid's cells.
  u32 index = g - pr->first;
  bool even = pr->target < 0 && em->beam <= 16.0f;
  f32 across01 = even ? ((f32)index + ek_hash_rand_f32(seed, 0xFFFFFFFFu - lo)) / (f32)pr->count
                      : ek_hash_rand_f32(seed, rnd++);
  f32 hue01 = even ? sl_fract((f32)index * 0.618034f + ek_hash_rand_f32(seed, 0xFFFFFF00u - lo))
                   : ek_hash_rand_f32(seed, rnd++);
  f32 phase = ek_hash_rand_f32(seed, rnd++);
  if (pr->target < 0) {
    // A laser: across its muzzle, straight ahead.
    f32 across = (across01 * 2.0f - 1.0f) * em->beam * 0.5f;
    d = v2(ek_cosf(em->angle), ek_sinf(em->angle));
    o = obj_to_world(em, v2(em->size[0] + 0.05f, across));
    deposit = true;
  } else {
    // A lamp: from a point of its disc, into the cone over the target.
    f32 r = em->size[0] * ek_sqrtf(ek_hash_rand_f32(seed, rnd++));
    f32 a = ek_hash_rand_f32(seed, rnd++) * 2.0f * EK_PI;
    o = v2(em->x + r * ek_cosf(a), em->y + r * ek_sinf(a));
    f32 dir = pr->aim + (ek_hash_rand_f32(seed, rnd++) * 2.0f - 1.0f) * pr->half;
    d = v2(ek_cosf(dir), ek_sinf(dir));
    if (em->cone < 179.5f) {
      // Spots light only inside their cone (softly, as rc_shared.bento's emission).
      f32 cosc = ek_cosf(em->cone * (EK_PI / 180.0f));
      f32 x = (d.x * ek_cosf(em->angle) + d.y * ek_sinf(em->angle) - (cosc - 0.04f)) / 0.08f;
      f32 k = ek_clampf(x, 0.0f, 1.0f);
      k = k * k * (3.0f - 2.0f * k);
      if (k <= 0.0f) return;
      for (u32 i = 0; i < 3; i++) c[i] *= k;
    }
    deposit = false;
  }
  f32 start = EK_MAX(c[0], EK_MAX(c[1], c[2]));
  if (start <= 0.0f) return;
  s32 skip = (s32)pr->emitter, inside = -1;
  f32 lambda = 0.0f;
  for (u32 ev = 0; ev < TR_EVENTS; ev++) {
    f32 u = ek_hash_rand_f32(seed, rnd++);
    if (inside >= 0) {
      // In glass: to where it leaves.
      const obj_t *gl = &t->objs[inside];
      span_t sp;
      if (!obj_span(gl, o, d, &sp) || sp.t_out <= 1e-4f) {
        inside = -1;
        continue;
      }
      ek_vec2_t end = v2_add(o, v2_scale(d, sp.t_out));
      tr_deposit(grid, touched, o, end, c, phase);
      // A tint, per 64 px.
      f32 tint[3] = { lin(gl->color.r), lin(gl->color.g), lin(gl->color.b) };
      for (u32 i = 0; i < 3; i++) c[i] *= ek_powf(EK_MAX(tint[i], 1e-3f), sp.t_out / 64.0f);
      o = end;
      ek_vec2_t nf = v2_scale(sp.n_out, -1.0f);
      f32 kw;
      if (tr_fresnel(&d, nf, tr_ior(gl, lambda), 1.0f, u, &kw)) inside = -1;
      for (u32 i = 0; i < 3; i++) c[i] *= kw;
      o = v2_add(o, v2_scale(d, 0.01f));
    } else {
      f32 th;
      ek_vec2_t n;
      s32 k = tr_nearest(t, o, d, skip, &th, &n);
      skip = -1;
      if (k < 0) {
        if (deposit) tr_deposit(grid, touched, o, v2_add(o, v2_scale(d, tr_world_exit(o, d))), c, phase);
        return;
      }
      ek_vec2_t hit = v2_add(o, v2_scale(d, th));
      if (deposit) tr_deposit(grid, touched, o, hit, c, phase);
      const obj_t *ob = &t->objs[k];
      if (ob->material == MAT_FILTER) {
        // Straight through, coloured (the cascades do filters; this is light already bent).
        span_t sp;
        f32 through = obj_span(ob, o, d, &sp) ? EK_MAX(sp.t_out - th, 0.0f) : 0.0f;
        ek_vec2_t out = v2_add(hit, v2_scale(d, through));
        obj_gpu_t gpu = obj_pack(ob); // its absorption per px
        f32 mid[3];
        for (u32 i = 0; i < 3; i++) mid[i] = c[i] * ek_exp2f(-gpu.c[i] * through * 0.5f * 1.44269504f);
        if (deposit) tr_deposit(grid, touched, hit, out, mid, phase);
        for (u32 i = 0; i < 3; i++) c[i] *= ek_exp2f(-gpu.c[i] * through * 1.44269504f);
        o = v2_add(out, v2_scale(d, 0.01f));
        skip = k;
      } else if (ob->material == MAT_MIRROR) {
        if (!deposit && k != pr->target) return;
        deposit = true;
        d = tr_reflect(d, n);
        f32 tint[3] = { lin(ob->color.r), lin(ob->color.g), lin(ob->color.b) };
        for (u32 i = 0; i < 3; i++) c[i] *= tint[i];
        o = v2_add(hit, v2_scale(d, 0.01f));
      } else if (ob->material == MAT_SPLITTER) {
        // Its colour passes, the rest is reflected, by chance at odds of the brightest of each.
        if (!deposit && k != pr->target) return;
        deposit = true;
        f32 pass[3] = { lin(ob->color.r), lin(ob->color.g), lin(ob->color.b) };
        f32 pt = 0.0f, prf = 0.0f;
        for (u32 i = 0; i < 3; i++) pt = EK_MAX(pt, c[i] * pass[i]), prf = EK_MAX(prf, c[i] * (1.0f - pass[i]));
        f32 odds = pt / EK_MAX(pt + prf, 1e-12f);
        if (u < odds) {
          span_t sp;
          f32 through = obj_span(ob, o, d, &sp) ? EK_MAX(sp.t_out, th) : th;
          for (u32 i = 0; i < 3; i++) c[i] *= pass[i] / odds;
          o = v2_add(o, v2_scale(d, through + 0.01f));
          skip = k;
        } else {
          for (u32 i = 0; i < 3; i++) c[i] *= (1.0f - pass[i]) / EK_MAX(1.0f - odds, 1e-6f);
          d = tr_reflect(d, n);
          o = v2_add(hit, v2_scale(d, 0.01f));
        }
      } else if (ob->material == MAT_GLASS) {
        if (!deposit && k != pr->target) return;
        deposit = true;
        if (lambda <= 0.0f && ob->dispersion > 0.0f) {
          // Into dispersive glass: from here on, one wavelength.
          f32 x = hue01 * (TR_LAMBDA_HI - TR_LAMBDA_LO);
          u32 at = EK_MIN((u32)x, (u32)(TR_LAMBDA_HI - TR_LAMBDA_LO));
          lambda = TR_LAMBDA_LO + x;
          for (u32 i = 0; i < 3; i++) c[i] *= t->spectrum[at][i];
        }
        f32 kw;
        if (tr_fresnel(&d, n, 1.0f, tr_ior(ob, lambda), u, &kw)) inside = k;
        for (u32 i = 0; i < 3; i++) c[i] *= kw;
        o = v2_add(hit, v2_scale(d, 0.01f));
      } else {
        return; // lights, walls and lasers take it
      }
    }
    if (EK_MAX(c[0], EK_MAX(c[1], c[2])) < start * 0.01f) return;
  }
}

static void tr_chunk(void *ctx, u64 chunk) {
  tracer_t *t = ctx;
  f32 *grid = t->grids + chunk * TR_CELLS * 3u;
  u8 *touched = t->touched + chunk * TR_TILES;
  // Clear what last frame's photons left.
  for (u32 tile = 0; tile < TR_TILES; tile++) {
    if (!touched[tile]) continue;
    u32 x0 = (tile % TR_TILES_X) * TR_TILE, y0 = (tile / TR_TILES_X) * TR_TILE;
    u32 w = EK_MIN(TR_TILE, TR_W - x0), h = EK_MIN(TR_TILE, TR_H - y0);
    for (u32 y = y0; y < y0 + h; y++) EK_MEM_ZERO(&grid[(y * TR_W + x0) * 3u], (u64)w * 3u * sizeof(f32));
    touched[tile] = 0;
  }
  for (u32 g = (u32)chunk; g < t->photons; g += TR_CHUNKS) tr_photon(t, g, grid, touched);
}

// A row of cells: the chunks summed (the tiles they touched), into the average over frames, out to the upload.
static void tr_gather(void *ctx, u64 row) {
  tracer_t *t = ctx;
  f32 sum[TR_W * 3u];
  EK_MEM_ZERO(sum, sizeof(sum));
  u32 tile_row = (u32)row / TR_TILE;
  for (u32 k = 0; k < TR_CHUNKS; k++) {
    const u8 *touched = t->touched + (u64)k * TR_TILES + tile_row * TR_TILES_X;
    const f32 *grid = t->grids + ((u64)k * TR_CELLS + (u64)row * TR_W) * 3u;
    for (u32 tx = 0; tx < TR_TILES_X; tx++) {
      if (!touched[tx]) continue;
      u32 lo = tx * TR_TILE * 3u, hi = EK_MIN((tx + 1u) * TR_TILE, TR_W) * 3u;
      for (u32 i = lo; i < hi; i++) sum[i] += grid[i];
    }
  }
  for (u32 x = 0; x < TR_W; x++) {
    u32 cell = (u32)row * TR_W + x;
    for (u32 i = 0; i < 3; i++) {
      f32 *h = &t->history[cell * 3u + i];
      *h += (sum[x * 3u + i] - *h) * t->blend;
      t->upload[cell * 4u + i] = *h;
    }
    t->upload[cell * 4u + 3u] = 0.0f;
  }
}

// The frame's caustics into t->upload. False when there is nothing to trace (no glass, mirror or laser lit).
static bool tr_run(tracer_t *t, const obj_t *objs, u32 count, u32 photons, u32 seed, f32 blend) {
  t->objs = objs;
  t->count = count;
  t->seed = seed;
  t->blend = blend;
  tr_plan(t, photons);
  if (!t->pair_count) return false;
  ek_lane_assist(tr_chunk, t, TR_CHUNKS);
  ek_lane_assist(tr_gather, t, TR_H);
  return true;
}
