// Particles and trails (ek_particles.h).

#define EK_PARTICLES_WIDE 4096u // from here lanes help
#define EK_PARTICLES_BLOCK 1024u

ek_particles_t ek_particles_make(ek_arena_t *arena, u32 capacity, u32 seed) {
  return (ek_particles_t){ .items = EK_PUSH_ARRAY(arena, ek_particle_t, capacity), .capacity = capacity, .seed = seed };
}

void ek_particles_clear(ek_particles_t *p) {
  p->count = 0;
  p->owed = 0.0f;
}

static f32 ek_span_at(ek_span_t s, f32 t) { return s.max > s.min ? s.min + (s.max - s.min) * t : s.min; }

static ek_vec3_t ek_particle_direction(const ek_emitter_t *how, f32 u, f32 v) {
  bool any = ek_vec3_length_sq(how->direction) == 0.0f;
  f32 cone = any ? 360.0f : EK_CLAMP(how->spread, 0.0f, 360.0f);
  if (how->flat) {
    f32 a = (any ? 0.0f : ek_atan2f(how->direction.y, how->direction.x)) + (u - 0.5f) * cone * (EK_PI / 180.0f), s, c;
    ek_sincosf(a, &s, &c);
    return (ek_vec3_t){ c, s, 0.0f };
  }
  ek_vec3_t w = any ? (ek_vec3_t){ 0, 1, 0 } : ek_vec3_normalize(how->direction);
  f32 low = ek_cosf(cone * 0.5f * (EK_PI / 180.0f)), z = 1.0f + (low - 1.0f) * u; // even over the cap of the sphere
  f32 r = ek_sqrtf(EK_MAX(1.0f - z * z, 0.0f)), s, c;
  ek_sincosf(v * 2.0f * EK_PI, &s, &c);
  ek_vec3_t t = ek_vec3_normalize(ek_vec3_perpendicular(w)), b = ek_vec3_cross(w, t);
  return ek_vec3_mad(ek_vec3_mad(ek_vec3_scale(w, z), t, r * c), b, r * s);
}

u32 ek_particles_emit(ek_particles_t *p, const ek_emitter_t *how, ek_vec3_t at, u32 count) {
  u32 made = EK_MIN(count, p->capacity - p->count);
  for (u32 i = 0; i < made; i++) {
    u32 id = p->born++;
    f32 r[10];
    for (u32 k = 0; k < EK_ARRAY_COUNT(r); k++) r[k] = ek_hash_rand_f32(p->seed, (u64)id * EK_ARRAY_COUNT(r) + k);
    bool lives = how->life.min > 0.0f || how->life.max > 0.0f, sized = how->size.min > 0.0f || how->size.max > 0.0f;
    ek_vec3_t from = { at.x + (r[0] - 0.5f) * how->box.x, at.y + (r[1] - 0.5f) * how->box.y, at.z + (r[2] - 0.5f) * how->box.z };
    p->items[p->count++] = (ek_particle_t){
      .position = from,
      .velocity = ek_vec3_mad(how->velocity, ek_particle_direction(how, r[3], r[4]), ek_span_at(how->speed, r[5])),
      .life = lives ? EK_MAX(ek_span_at(how->life, r[6]), 0.001f) : 1.0f,
      .size = sized ? ek_span_at(how->size, r[7]) : 1.0f,
      .spin = ek_span_at(how->spin, r[8]),
      .angle = how->turned ? r[9] * 360.0f : 0.0f,
      .id = id,
    };
  }
  return made;
}

void ek_particles_stream(ek_particles_t *p, const ek_emitter_t *how, ek_vec3_t at, f32 dt) {
  p->owed += EK_MAX(how->rate * dt, 0.0f);
  u32 n = (u32)EK_MIN(p->owed, (f32)p->capacity);
  p->owed = EK_MIN(p->owed - (f32)n, 1.0f); // a stall doesn't come back as a burst
  ek_particles_emit(p, how, at, n);
}

typedef struct {
  ek_particles_t *p;
  ek_vec3_t gravity;
  f32 dt, keep;
} ek_particles_job_t;

static void ek_particles_block(void *ctx, u64 index) {
  const ek_particles_job_t *job = ctx;
  u32 end = EK_MIN(((u32)index + 1u) * EK_PARTICLES_BLOCK, job->p->count);
  for (u32 i = (u32)index * EK_PARTICLES_BLOCK; i < end; i++) {
    ek_particle_t *q = &job->p->items[i];
    q->age += job->dt;
    q->velocity = ek_vec3_scale(ek_vec3_mad(q->velocity, job->gravity, job->dt), job->keep);
    q->position = ek_vec3_mad(q->position, q->velocity, job->dt);
    q->angle += q->spin * job->dt;
  }
}

void ek_particles_update(ek_particles_t *p, const ek_emitter_t *how, f32 dt) {
  ek_particles_job_t job = { p, how->gravity, dt, how->drag > 0.0f ? ek_exp2f(-1.44269504f * how->drag * dt) : 1.0f };
  u32 blocks = (p->count + EK_PARTICLES_BLOCK - 1u) / EK_PARTICLES_BLOCK;
  if (p->count >= EK_PARTICLES_WIDE && ek_lane_can_assist()) ek_lane_assist(ek_particles_block, &job, blocks);
  else for (u32 b = 0; b < blocks; b++) ek_particles_block(&job, b);
  u32 kept = 0; // in order: a system without depth draws the same way every frame
  for (u32 i = 0; i < p->count; i++) {
    if (p->items[i].age < p->items[i].life) {
      if (kept != i) p->items[kept] = p->items[i];
      kept++;
    }
  }
  p->count = kept;
}

static f32 ek_particle_t01(const ek_particle_t *q) { return EK_CLAMP(q->age / q->life, 0.0f, 1.0f); }

f32 ek_particle_size(const ek_particle_t *q, const ek_emitter_t *how) {
  return q->size * ek_lerpf(1.0f, how->size_end, ek_particle_t01(q));
}

static u8 ek_particle_mix(u8 a, u8 b, f32 t) { return (u8)(ek_lerpf((f32)a, (f32)b, t) + 0.5f); }

ek_color_t ek_particle_color(const ek_particle_t *q, const ek_emitter_t *how) {
  ek_color_t a = how->color, b = how->color_end;
  if (!(a.r | a.g | a.b | a.a)) a = EK_WHITE;
  if (!(b.r | b.g | b.b | b.a)) b = EK_COLOR(a.r, a.g, a.b, 0);
  f32 t = ek_particle_t01(q);
  ek_color_t c = { ek_particle_mix(a.r, b.r, t), ek_particle_mix(a.g, b.g, t), ek_particle_mix(a.b, b.b, t), ek_particle_mix(a.a, b.a, t) };
  if (how->fade_in > 0.0f && t < how->fade_in) c.a = (u8)((f32)c.a * (t / how->fade_in) + 0.5f);
  return c;
}

u32 ek_particle_frame(const ek_particle_t *q, const ek_emitter_t *how) {
  return how->frames ? EK_MIN((u32)(ek_particle_t01(q) * (f32)how->frames), how->frames - 1u) : 0u;
}

// ---------------------------------------------------------------------------
// Trails

void ek_trail_clear(ek_trail_t *t) { t->first = t->count = 0; }

ek_vec3_t ek_trail_point(const ek_trail_t *t, u32 i, f32 *age) {
  u32 at = (t->first + i) % EK_TRAIL_POINTS;
  if (age) *age = t->ages[at];
  return t->points[at];
}

void ek_trail_update(ek_trail_t *t, ek_vec3_t at, f32 spacing, f32 life, f32 dt) {
  for (u32 i = 0; i < t->count; i++) t->ages[(t->first + i) % EK_TRAIL_POINTS] += dt;
  while (t->count && t->ages[t->first] >= life) {
    t->first = (t->first + 1u) % EK_TRAIL_POINTS;
    t->count--;
  }
  if (t->count) {
    ek_vec3_t last = ek_trail_point(t, t->count - 1u, NULL);
    if (ek_vec3_distance(last, at) < EK_MAX(spacing, 1e-6f)) return;
  }
  if (t->count == EK_TRAIL_POINTS) {
    t->first = (t->first + 1u) % EK_TRAIL_POINTS;
    t->count--;
  }
  u32 slot = (t->first + t->count++) % EK_TRAIL_POINTS;
  t->points[slot] = at;
  t->ages[slot] = 0.0f;
}
