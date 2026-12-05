// 2D Contact Solver: Scalar Overflow + 4-Wide SoA SIMD (SSE2/NEON/wasm_simd128/scalar-4)
// Exact Box2D v3 Soft Step TGS equations:
// - Prepare (contact_softness vs static_softness, TOI rigid separation, normal/tangent/rolling masses)
// - WarmStart (normal + tangent + rolling impulses)
// - PushContacts (non-penetration ONLY: soft bias when s <= 0, speculative s*inv_h when s > 0)
// - SolveContacts (relaxation: zero-bias normal + speculative + rolling resistance + Coulomb friction)
// - ApplyRestitution (Poisson kinetic restitution with zero-energy-gain allowance clamp)
// - StoreImpulses (write back to contact_sim.manifold + flag contact hit events)
// Unity fragment included via ek_phys2d.c / ek_engine.c.

#include "physics/2d/ek_phys2d_internal.h"

// ---------------------------------------------------------------------------
// 4-Wide SoA SIMD Body Gather / Scatter & Helpers

typedef struct { ek_fw_t x, y; } ek_v2w_t;
typedef struct { ek_fw_t c, s; } ek_rotw_t;

typedef struct {
  ek_v2w_t v;
  ek_fw_t w;
  ek_fw_t flags;
  ek_v2w_t dp;
  ek_rotw_t dq;
} ek_phys2d_state_w4_t;

typedef struct {
  ek_v2w_t v;
  ek_fw_t w;
  ek_fw_t flags;
} ek_phys2d_vel_w4_t;

EK_PHYS_INLINE ek_fw_t ek_phys2d_dot_w4(ek_v2w_t a, ek_v2w_t b) {
  return ek_fw_add(ek_fw_mul(a.x, b.x), ek_fw_mul(a.y, b.y));
}

EK_PHYS_INLINE ek_fw_t ek_phys2d_cross_w4(ek_v2w_t a, ek_v2w_t b) {
  return ek_fw_sub(ek_fw_mul(a.x, b.y), ek_fw_mul(a.y, b.x));
}

EK_PHYS_INLINE ek_v2w_t ek_phys2d_rot_w4(ek_rotw_t q, ek_v2w_t v) {
  return (ek_v2w_t){
    ek_fw_sub(ek_fw_mul(q.c, v.x), ek_fw_mul(q.s, v.y)),
    ek_fw_add(ek_fw_mul(q.s, v.x), ek_fw_mul(q.c, v.y)),
  };
}

EK_PHYS_INLINE ek_fw_t ek_phys2d_sym_clamp_w4(ek_fw_t a, ek_fw_t b) {
  return ek_fw_max(ek_fw_neg(b), ek_fw_min(a, b));
}

#if defined(EK_PHYS_SIMD_AVX2)
// In-lane 4x4 transpose across both 128-bit halves of four __m256 registers (8 instructions!)
#define EK_AVX2_TRANSPOSE4_PS(r0, r1, r2, r3)            \
  do {                                                   \
    __m256 _t0 = _mm256_unpacklo_ps((r0), (r1));         \
    __m256 _t2 = _mm256_unpacklo_ps((r2), (r3));         \
    __m256 _t1 = _mm256_unpackhi_ps((r0), (r1));         \
    __m256 _t3 = _mm256_unpackhi_ps((r2), (r3));         \
    (r0) = _mm256_shuffle_ps(_t0, _t2, _MM_SHUFFLE(1, 0, 1, 0)); \
    (r1) = _mm256_shuffle_ps(_t0, _t2, _MM_SHUFFLE(3, 2, 3, 2)); \
    (r2) = _mm256_shuffle_ps(_t1, _t3, _MM_SHUFFLE(1, 0, 1, 0)); \
    (r3) = _mm256_shuffle_ps(_t1, _t3, _MM_SHUFFLE(3, 2, 3, 2)); \
  } while (0)
#endif

EK_PHYS_INLINE ek_phys2d_state_w4_t ek_phys2d_gather_w4(const ek_phys2d_body_state_t *states, const s32 indices[EK_PHYS_SIMD_WIDTH]) {
#if defined(EK_PHYS_SIMD_AVX2)
  __m128 id_a = _mm_setzero_ps();
  __m128 id_b = _mm_setr_ps(0.0f, 0.0f, 1.0f, 0.0f);
  s32 i0 = indices[0] - 1, i1 = indices[1] - 1, i2 = indices[2] - 1, i3 = indices[3] - 1;
  s32 i4 = indices[4] - 1, i5 = indices[5] - 1, i6 = indices[6] - 1, i7 = indices[7] - 1;

  __m256 a0 = _mm256_insertf128_ps(_mm256_castps128_ps256(i0 < 0 ? id_a : _mm_loadu_ps(&states[i0].linear_velocity.x)),
                                   i4 < 0 ? id_a : _mm_loadu_ps(&states[i4].linear_velocity.x), 1);
  __m256 a1 = _mm256_insertf128_ps(_mm256_castps128_ps256(i1 < 0 ? id_a : _mm_loadu_ps(&states[i1].linear_velocity.x)),
                                   i5 < 0 ? id_a : _mm_loadu_ps(&states[i5].linear_velocity.x), 1);
  __m256 a2 = _mm256_insertf128_ps(_mm256_castps128_ps256(i2 < 0 ? id_a : _mm_loadu_ps(&states[i2].linear_velocity.x)),
                                   i6 < 0 ? id_a : _mm_loadu_ps(&states[i6].linear_velocity.x), 1);
  __m256 a3 = _mm256_insertf128_ps(_mm256_castps128_ps256(i3 < 0 ? id_a : _mm_loadu_ps(&states[i3].linear_velocity.x)),
                                   i7 < 0 ? id_a : _mm_loadu_ps(&states[i7].linear_velocity.x), 1);

  __m256 b0 = _mm256_insertf128_ps(_mm256_castps128_ps256(i0 < 0 ? id_b : _mm_loadu_ps(&states[i0].delta_position.x)),
                                   i4 < 0 ? id_b : _mm_loadu_ps(&states[i4].delta_position.x), 1);
  __m256 b1 = _mm256_insertf128_ps(_mm256_castps128_ps256(i1 < 0 ? id_b : _mm_loadu_ps(&states[i1].delta_position.x)),
                                   i5 < 0 ? id_b : _mm_loadu_ps(&states[i5].delta_position.x), 1);
  __m256 b2 = _mm256_insertf128_ps(_mm256_castps128_ps256(i2 < 0 ? id_b : _mm_loadu_ps(&states[i2].delta_position.x)),
                                   i6 < 0 ? id_b : _mm_loadu_ps(&states[i6].delta_position.x), 1);
  __m256 b3 = _mm256_insertf128_ps(_mm256_castps128_ps256(i3 < 0 ? id_b : _mm_loadu_ps(&states[i3].delta_position.x)),
                                   i7 < 0 ? id_b : _mm_loadu_ps(&states[i7].delta_position.x), 1);

  EK_AVX2_TRANSPOSE4_PS(a0, a1, a2, a3);
  EK_AVX2_TRANSPOSE4_PS(b0, b1, b2, b3);
  return (ek_phys2d_state_w4_t){ .v = { a0, a1 }, .w = a2, .flags = a3, .dp = { b0, b1 }, .dq = { b2, b3 } };
#elif defined(EK_PHYS_SIMD_SSE2)
  s32 i0 = indices[0] - 1, i1 = indices[1] - 1, i2 = indices[2] - 1, i3 = indices[3] - 1;
  __m128 id_a = _mm_setzero_ps();
  __m128 id_b = _mm_setr_ps(0.0f, 0.0f, 1.0f, 0.0f);
  __m128 a0 = i0 < 0 ? id_a : _mm_loadu_ps(&states[i0].linear_velocity.x);
  __m128 a1 = i1 < 0 ? id_a : _mm_loadu_ps(&states[i1].linear_velocity.x);
  __m128 a2 = i2 < 0 ? id_a : _mm_loadu_ps(&states[i2].linear_velocity.x);
  __m128 a3 = i3 < 0 ? id_a : _mm_loadu_ps(&states[i3].linear_velocity.x);
  __m128 b0 = i0 < 0 ? id_b : _mm_loadu_ps(&states[i0].delta_position.x);
  __m128 b1 = i1 < 0 ? id_b : _mm_loadu_ps(&states[i1].delta_position.x);
  __m128 b2 = i2 < 0 ? id_b : _mm_loadu_ps(&states[i2].delta_position.x);
  __m128 b3 = i3 < 0 ? id_b : _mm_loadu_ps(&states[i3].delta_position.x);
  _MM_TRANSPOSE4_PS(a0, a1, a2, a3);
  _MM_TRANSPOSE4_PS(b0, b1, b2, b3);
  return (ek_phys2d_state_w4_t){ .v = { a0, a1 }, .w = a2, .flags = a3, .dp = { b0, b1 }, .dq = { b2, b3 } };
#else
  s32 i0 = indices[0] - 1, i1 = indices[1] - 1, i2 = indices[2] - 1, i3 = indices[3] - 1;
  const ek_phys2d_body_state_t *s0 = i0 < 0 ? &ek_phys2d_identity_body_state : &states[i0];
  const ek_phys2d_body_state_t *s1 = i1 < 0 ? &ek_phys2d_identity_body_state : &states[i1];
  const ek_phys2d_body_state_t *s2 = i2 < 0 ? &ek_phys2d_identity_body_state : &states[i2];
  const ek_phys2d_body_state_t *s3 = i3 < 0 ? &ek_phys2d_identity_body_state : &states[i3];
  f32 vx[4]  = { s0->linear_velocity.x, s1->linear_velocity.x, s2->linear_velocity.x, s3->linear_velocity.x };
  f32 vy[4]  = { s0->linear_velocity.y, s1->linear_velocity.y, s2->linear_velocity.y, s3->linear_velocity.y };
  f32 w[4]   = { s0->angular_velocity,  s1->angular_velocity,  s2->angular_velocity,  s3->angular_velocity };
  f32 dpx[4] = { s0->delta_position.x,  s1->delta_position.x,  s2->delta_position.x,  s3->delta_position.x };
  f32 dpy[4] = { s0->delta_position.y,  s1->delta_position.y,  s2->delta_position.y,  s3->delta_position.y };
  f32 dqc[4] = { s0->delta_rotation.c,  s1->delta_rotation.c,  s2->delta_rotation.c,  s3->delta_rotation.c };
  f32 dqs[4] = { s0->delta_rotation.s,  s1->delta_rotation.s,  s2->delta_rotation.s,  s3->delta_rotation.s };
  return (ek_phys2d_state_w4_t){
    .v = { ek_fw_load(vx), ek_fw_load(vy) }, .w = ek_fw_load(w), .flags = ek_fw_zero(),
    .dp = { ek_fw_load(dpx), ek_fw_load(dpy) }, .dq = { ek_fw_load(dqc), ek_fw_load(dqs) },
  };
#endif
}

EK_PHYS_INLINE void ek_phys2d_scatter_w4(ek_phys2d_body_state_t *states, const s32 indices[EK_PHYS_SIMD_WIDTH], const ek_phys2d_state_w4_t *sw) {
#if defined(EK_PHYS_SIMD_AVX2)
  __m256 r0 = sw->v.x, r1 = sw->v.y, r2 = sw->w, r3 = sw->flags;
  EK_AVX2_TRANSPOSE4_PS(r0, r1, r2, r3);
  s32 i0 = indices[0] - 1, i1 = indices[1] - 1, i2 = indices[2] - 1, i3 = indices[3] - 1;
  s32 i4 = indices[4] - 1, i5 = indices[5] - 1, i6 = indices[6] - 1, i7 = indices[7] - 1;
  if (i0 >= 0 && (states[i0].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i0].linear_velocity.x, _mm256_castps256_ps128(r0));
  if (i1 >= 0 && (states[i1].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i1].linear_velocity.x, _mm256_castps256_ps128(r1));
  if (i2 >= 0 && (states[i2].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i2].linear_velocity.x, _mm256_castps256_ps128(r2));
  if (i3 >= 0 && (states[i3].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i3].linear_velocity.x, _mm256_castps256_ps128(r3));
  if (i4 >= 0 && (states[i4].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i4].linear_velocity.x, _mm256_extractf128_ps(r0, 1));
  if (i5 >= 0 && (states[i5].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i5].linear_velocity.x, _mm256_extractf128_ps(r1, 1));
  if (i6 >= 0 && (states[i6].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i6].linear_velocity.x, _mm256_extractf128_ps(r2, 1));
  if (i7 >= 0 && (states[i7].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i7].linear_velocity.x, _mm256_extractf128_ps(r3, 1));
#elif defined(EK_PHYS_SIMD_SSE2)
  __m128 r0 = sw->v.x, r1 = sw->v.y, r2 = sw->w, r3 = sw->flags;
  _MM_TRANSPOSE4_PS(r0, r1, r2, r3);
  s32 i0 = indices[0] - 1, i1 = indices[1] - 1, i2 = indices[2] - 1, i3 = indices[3] - 1;
  if (i0 >= 0 && (states[i0].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i0].linear_velocity.x, r0);
  if (i1 >= 0 && (states[i1].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i1].linear_velocity.x, r1);
  if (i2 >= 0 && (states[i2].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i2].linear_velocity.x, r2);
  if (i3 >= 0 && (states[i3].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i3].linear_velocity.x, r3);
#else
  f32 vx[4], vy[4], w[4];
  ek_fw_store(vx, sw->v.x); ek_fw_store(vy, sw->v.y); ek_fw_store(w, sw->w);
  for (u32 k = 0u; k < 4u; k++) {
    s32 idx = indices[k] - 1;
    if (idx >= 0 && (states[idx].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) {
      states[idx].linear_velocity.x = vx[k];
      states[idx].linear_velocity.y = vy[k];
      states[idx].angular_velocity  = w[k];
    }
  }
#endif
}

EK_PHYS_INLINE ek_phys2d_vel_w4_t ek_phys2d_gather_vel_w4(const ek_phys2d_body_state_t *states, const s32 indices[EK_PHYS_SIMD_WIDTH]) {
#if defined(EK_PHYS_SIMD_AVX2)
  __m128 id_a = _mm_setzero_ps();
  s32 i0 = indices[0] - 1, i1 = indices[1] - 1, i2 = indices[2] - 1, i3 = indices[3] - 1;
  s32 i4 = indices[4] - 1, i5 = indices[5] - 1, i6 = indices[6] - 1, i7 = indices[7] - 1;
  __m256 a0 = _mm256_insertf128_ps(_mm256_castps128_ps256(i0 < 0 ? id_a : _mm_loadu_ps(&states[i0].linear_velocity.x)),
                                   i4 < 0 ? id_a : _mm_loadu_ps(&states[i4].linear_velocity.x), 1);
  __m256 a1 = _mm256_insertf128_ps(_mm256_castps128_ps256(i1 < 0 ? id_a : _mm_loadu_ps(&states[i1].linear_velocity.x)),
                                   i5 < 0 ? id_a : _mm_loadu_ps(&states[i5].linear_velocity.x), 1);
  __m256 a2 = _mm256_insertf128_ps(_mm256_castps128_ps256(i2 < 0 ? id_a : _mm_loadu_ps(&states[i2].linear_velocity.x)),
                                   i6 < 0 ? id_a : _mm_loadu_ps(&states[i6].linear_velocity.x), 1);
  __m256 a3 = _mm256_insertf128_ps(_mm256_castps128_ps256(i3 < 0 ? id_a : _mm_loadu_ps(&states[i3].linear_velocity.x)),
                                   i7 < 0 ? id_a : _mm_loadu_ps(&states[i7].linear_velocity.x), 1);
  EK_AVX2_TRANSPOSE4_PS(a0, a1, a2, a3);
  return (ek_phys2d_vel_w4_t){ .v = { a0, a1 }, .w = a2, .flags = a3 };
#elif defined(EK_PHYS_SIMD_SSE2)
  s32 i0 = indices[0] - 1, i1 = indices[1] - 1, i2 = indices[2] - 1, i3 = indices[3] - 1;
  __m128 id_a = _mm_setzero_ps();
  __m128 a0 = i0 < 0 ? id_a : _mm_loadu_ps(&states[i0].linear_velocity.x);
  __m128 a1 = i1 < 0 ? id_a : _mm_loadu_ps(&states[i1].linear_velocity.x);
  __m128 a2 = i2 < 0 ? id_a : _mm_loadu_ps(&states[i2].linear_velocity.x);
  __m128 a3 = i3 < 0 ? id_a : _mm_loadu_ps(&states[i3].linear_velocity.x);
  _MM_TRANSPOSE4_PS(a0, a1, a2, a3);
  return (ek_phys2d_vel_w4_t){ .v = { a0, a1 }, .w = a2, .flags = a3 };
#else
  s32 i0 = indices[0] - 1, i1 = indices[1] - 1, i2 = indices[2] - 1, i3 = indices[3] - 1;
  const ek_phys2d_body_state_t *s0 = i0 < 0 ? &ek_phys2d_identity_body_state : &states[i0];
  const ek_phys2d_body_state_t *s1 = i1 < 0 ? &ek_phys2d_identity_body_state : &states[i1];
  const ek_phys2d_body_state_t *s2 = i2 < 0 ? &ek_phys2d_identity_body_state : &states[i2];
  const ek_phys2d_body_state_t *s3 = i3 < 0 ? &ek_phys2d_identity_body_state : &states[i3];
  f32 vx[4] = { s0->linear_velocity.x, s1->linear_velocity.x, s2->linear_velocity.x, s3->linear_velocity.x };
  f32 vy[4] = { s0->linear_velocity.y, s1->linear_velocity.y, s2->linear_velocity.y, s3->linear_velocity.y };
  f32 w[4]  = { s0->angular_velocity,  s1->angular_velocity,  s2->angular_velocity,  s3->angular_velocity };
  return (ek_phys2d_vel_w4_t){ .v = { ek_fw_load(vx), ek_fw_load(vy) }, .w = ek_fw_load(w), .flags = ek_fw_zero() };
#endif
}

EK_PHYS_INLINE void ek_phys2d_scatter_vel_w4(ek_phys2d_body_state_t *states, const s32 indices[EK_PHYS_SIMD_WIDTH], const ek_phys2d_vel_w4_t *sw) {
#if defined(EK_PHYS_SIMD_AVX2)
  __m256 r0 = sw->v.x, r1 = sw->v.y, r2 = sw->w, r3 = sw->flags;
  EK_AVX2_TRANSPOSE4_PS(r0, r1, r2, r3);
  s32 i0 = indices[0] - 1, i1 = indices[1] - 1, i2 = indices[2] - 1, i3 = indices[3] - 1;
  s32 i4 = indices[4] - 1, i5 = indices[5] - 1, i6 = indices[6] - 1, i7 = indices[7] - 1;
  if (i0 >= 0 && (states[i0].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i0].linear_velocity.x, _mm256_castps256_ps128(r0));
  if (i1 >= 0 && (states[i1].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i1].linear_velocity.x, _mm256_castps256_ps128(r1));
  if (i2 >= 0 && (states[i2].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i2].linear_velocity.x, _mm256_castps256_ps128(r2));
  if (i3 >= 0 && (states[i3].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i3].linear_velocity.x, _mm256_castps256_ps128(r3));
  if (i4 >= 0 && (states[i4].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i4].linear_velocity.x, _mm256_extractf128_ps(r0, 1));
  if (i5 >= 0 && (states[i5].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i5].linear_velocity.x, _mm256_extractf128_ps(r1, 1));
  if (i6 >= 0 && (states[i6].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i6].linear_velocity.x, _mm256_extractf128_ps(r2, 1));
  if (i7 >= 0 && (states[i7].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i7].linear_velocity.x, _mm256_extractf128_ps(r3, 1));
#elif defined(EK_PHYS_SIMD_SSE2)
  __m128 r0 = sw->v.x, r1 = sw->v.y, r2 = sw->w, r3 = sw->flags;
  _MM_TRANSPOSE4_PS(r0, r1, r2, r3);
  s32 i0 = indices[0] - 1, i1 = indices[1] - 1, i2 = indices[2] - 1, i3 = indices[3] - 1;
  if (i0 >= 0 && (states[i0].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i0].linear_velocity.x, r0);
  if (i1 >= 0 && (states[i1].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i1].linear_velocity.x, r1);
  if (i2 >= 0 && (states[i2].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i2].linear_velocity.x, r2);
  if (i3 >= 0 && (states[i3].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) _mm_storeu_ps(&states[i3].linear_velocity.x, r3);
#else
  f32 vx[4], vy[4], w[4];
  ek_fw_store(vx, sw->v.x); ek_fw_store(vy, sw->v.y); ek_fw_store(w, sw->w);
  for (u32 k = 0u; k < 4u; k++) {
    s32 idx = indices[k] - 1;
    if (idx >= 0 && (states[idx].flags & EK_PHYS2D_BODY_DYNAMIC_FLAG)) {
      states[idx].linear_velocity.x = vx[k];
      states[idx].linear_velocity.y = vy[k];
      states[idx].angular_velocity  = w[k];
    }
  }
#endif
}

// ---------------------------------------------------------------------------
// 4-Wide Contact Prepare / WarmStart / Push / Solve / Restitution / Store

// Box2D's contact_solver_wide.inl, operation for operation (so results match it bit for bit).
static void ek_phys2d_prepare_contacts_w4(const ek_phys2d_world_t *w, ek_phys2d_contact_sim_t *sims, u32 sim_count,
                                      ek_phys2d_contact_w4_t *wide, u32 wide_start, u32 wide_count,
                                      const ek_phys2d_body_state_t *states, ek_phys_softness_t contact_soft,
                                      ek_phys_softness_t static_soft, sp_atomic_u32_t *any_restitution) {
  f32 warm_scale = w->enable_warm_starting ? 1.0f : 0.0f;
  f32 toi_sep_floor = EK_PHYS2D_TOI_RIGID_SEP(w->length_units_per_meter);
  f32 toi_sep_limit = EK_PHYS2D_TOI_RIGID_SEP_LIMIT(w->length_units_per_meter);
  bool any_rest = false;

  for (u32 wi = wide_start; wi < wide_start + wide_count; wi++) {
    ek_phys2d_contact_w4_t *c = wide + wi;
    for (u32 k = 0u; k < EK_PHYS_SIMD_WIDTH; k++) { c->index_a[k] = 0; c->index_b[k] = 0; }
    c->total_normal_impulse1 = ek_fw_zero();
    c->total_normal_impulse2 = ek_fw_zero();
    c->rest_impulse1 = ek_fw_zero();
    c->rest_impulse2 = ek_fw_zero();

    f32 inv_ma[EK_PHYS_SIMD_WIDTH] = { 0 }, inv_mb[EK_PHYS_SIMD_WIDTH] = { 0 }, inv_ia[EK_PHYS_SIMD_WIDTH] = { 0 }, inv_ib[EK_PHYS_SIMD_WIDTH] = { 0 };
    f32 nx[EK_PHYS_SIMD_WIDTH] = { 0 }, ny[EK_PHYS_SIMD_WIDTH] = { 0 };
    f32 fric[EK_PHYS_SIMD_WIDTH] = { 0 }, tspeed[EK_PHYS_SIMD_WIDTH] = { 0 }, rres[EK_PHYS_SIMD_WIDTH] = { 0 }, rimp[EK_PHYS_SIMD_WIDTH] = { 0 };
    f32 br[EK_PHYS_SIMD_WIDTH] = { 0 }, ms[EK_PHYS_SIMD_WIDTH] = { 0 }, is[EK_PHYS_SIMD_WIDTH] = { 0 };
    f32 ax[2][EK_PHYS_SIMD_WIDTH] = { { 0 } }, ay[2][EK_PHYS_SIMD_WIDTH] = { { 0 } }, bx[2][EK_PHYS_SIMD_WIDTH] = { { 0 } }, by[2][EK_PHYS_SIMD_WIDTH] = { { 0 } };
    f32 nm[2][EK_PHYS_SIMD_WIDTH] = { { 0 } }, tm[2][EK_PHYS_SIMD_WIDTH] = { { 0 } }, bs[2][EK_PHYS_SIMD_WIDTH] = { { 0 } };
    f32 ni[2][EK_PHYS_SIMD_WIDTH] = { { 0 } }, ti[2][EK_PHYS_SIMD_WIDTH] = { { 0 } }, rv[2][EK_PHYS_SIMD_WIDTH] = { { 0 } };
    f32 rest[EK_PHYS_SIMD_WIDTH] = { 0 };
    bool sample = false;

    u32 base = wi * EK_PHYS_SIMD_WIDTH;
    for (u32 lane = 0u; lane < EK_PHYS_SIMD_WIDTH; lane++) {
      u32 si = base + lane;
      if (si >= sim_count) continue;
      ek_phys2d_contact_sim_t *cs = sims + si;
      if ((cs->sim_flags & EK_PHYS2D_SIM_ENABLE_HIT_EVENT) || cs->restitution > 0.0f) sample = true;
    }

    for (u32 lane = 0u; lane < EK_PHYS_SIMD_WIDTH; lane++) {
      u32 si = base + lane;
      if (si >= sim_count) continue;
      ek_phys2d_contact_sim_t *cs = sims + si;
      ek_phys2d_manifold_t *m = &cs->manifold;

      s32 idx_a = ek_phys2d_decode_awake_idx(cs->encoded_body_sim_a);
      s32 idx_b = ek_phys2d_decode_awake_idx(cs->encoded_body_sim_b);
      c->index_a[lane] = idx_a + 1;
      c->index_b[lane] = idx_b + 1;

      f32 mA = cs->inv_mass_a, iA = cs->inv_ia;
      f32 mB = cs->inv_mass_b, iB = cs->inv_ib;
      inv_ma[lane] = mA; inv_mb[lane] = mB;
      inv_ia[lane] = iA; inv_ib[lane] = iB;

      ek_vec2_t normal = m->normal;
      ek_vec2_t tangent = ek_phys2d_right_perp(normal);
      nx[lane] = normal.x; ny[lane] = normal.y;
      fric[lane] = cs->friction;
      tspeed[lane] = cs->tangent_speed;
      rres[lane] = cs->rolling_resistance;
      rimp[lane] = warm_scale * m->rolling_impulse;
      rest[lane] = cs->restitution;
      if (cs->restitution > 0.0f) any_rest = true;

      // Static softness when either body is static (no awake index).
      ek_phys_softness_t soft = (idx_a == EK_PHYS2D_NULL_INDEX || idx_b == EK_PHYS2D_NULL_INDEX) ? static_soft : contact_soft;
      br[lane] = soft.bias_rate;
      ms[lane] = soft.mass_scale;
      is[lane] = soft.impulse_scale;

      // Separation tweak to make contacts more rigid after a TOI event.
      f32 sep_floor = (cs->sim_flags & EK_PHYS2D_SIM_HAD_TOI) ? toi_sep_floor : -FLT_MAX;

      ek_vec2_t vA = { 0.0f, 0.0f }, vB = { 0.0f, 0.0f };
      f32 wA = 0.0f, wB = 0.0f;
      if (sample) {
        if (idx_a >= 0) { vA = states[idx_a].linear_velocity; wA = states[idx_a].angular_velocity; }
        if (idx_b >= 0) { vB = states[idx_b].linear_velocity; wB = states[idx_b].angular_velocity; }
      }

      // Box2D gathers both manifold points (the manifold is zeroed past its point count).
      for (u32 p = 0u; p < 2u; p++) {
        ek_phys2d_manifold_point_t *mp = &m->points[p];
        ek_vec2_t rA = mp->anchor_a, rB = mp->anchor_b;
        ax[p][lane] = rA.x; ay[p][lane] = rA.y;
        bx[p][lane] = rB.x; by[p][lane] = rB.y;
        f32 sep = mp->separation;
        if (sep > toi_sep_limit) sep = ek_phys_maxf(sep, sep_floor);
        f32 offset = (rB.x - rA.x) * normal.x + (rB.y - rA.y) * normal.y;
        bs[p][lane] = sep - offset;
        ni[p][lane] = warm_scale * mp->normal_impulse;
        ti[p][lane] = warm_scale * mp->tangent_impulse;

        f32 rnA = rA.x * normal.y - rA.y * normal.x;
        f32 rnB = rB.x * normal.y - rB.y * normal.x;
        f32 k = mA + mB;
        k = k + iA * (rnA * rnA);
        k = k + iB * (rnB * rnB);
        nm[p][lane] = k > 0.0f ? 1.0f / k : 0.0f;

        f32 rtA = rA.x * tangent.y - rA.y * tangent.x;
        f32 rtB = rB.x * tangent.y - rB.y * tangent.x;
        k = mA + mB;
        k = k + iA * (rtA * rtA);
        k = k + iB * (rtB * rtB);
        tm[p][lane] = k > 0.0f ? 1.0f / k : 0.0f;

        if (sample) {
          // Relative normal velocity at the contact (restitution and hit events).
          f32 dvx = (vB.x - wB * rB.y) - (vA.x - wA * rA.y);
          f32 dvy = (vB.y + wB * rB.x) - (vA.y + wA * rA.x);
          f32 vn = dvx * normal.x + dvy * normal.y;
          rv[p][lane] = vn;
          if (m->point_count > p) mp->normal_velocity = vn;
        }
      }
      // Zero effective mass on lanes with only one point.
      if (m->point_count < 2u) { nm[1][lane] = 0.0f; tm[1][lane] = 0.0f; }
    }

    c->inv_mass_a = ek_fw_load(inv_ma); c->inv_mass_b = ek_fw_load(inv_mb);
    c->inv_ia = ek_fw_load(inv_ia);     c->inv_ib = ek_fw_load(inv_ib);
    c->normal_x = ek_fw_load(nx);       c->normal_y = ek_fw_load(ny);
    c->friction = ek_fw_load(fric);     c->tangent_speed = ek_fw_load(tspeed);
    c->rolling_resistance = ek_fw_load(rres);
    c->rolling_impulse = ek_fw_load(rimp);
    c->bias_rate = ek_fw_load(br);
    c->mass_scale = ek_fw_load(ms);
    c->impulse_scale = ek_fw_load(is);
    c->anchor_a1_x = ek_fw_load(ax[0]);  c->anchor_a1_y = ek_fw_load(ay[0]);
    c->anchor_b1_x = ek_fw_load(bx[0]);  c->anchor_b1_y = ek_fw_load(by[0]);
    c->normal_mass1 = ek_fw_load(nm[0]); c->tangent_mass1 = ek_fw_load(tm[0]);
    c->base_sep1 = ek_fw_load(bs[0]);
    c->normal_impulse1 = ek_fw_load(ni[0]); c->tangent_impulse1 = ek_fw_load(ti[0]);
    c->anchor_a2_x = ek_fw_load(ax[1]);  c->anchor_a2_y = ek_fw_load(ay[1]);
    c->anchor_b2_x = ek_fw_load(bx[1]);  c->anchor_b2_y = ek_fw_load(by[1]);
    c->normal_mass2 = ek_fw_load(nm[1]); c->tangent_mass2 = ek_fw_load(tm[1]);
    c->base_sep2 = ek_fw_load(bs[1]);
    c->normal_impulse2 = ek_fw_load(ni[1]); c->tangent_impulse2 = ek_fw_load(ti[1]);
    c->restitution = ek_fw_load(rest);
    c->rel_vel1 = ek_fw_load(rv[0]);     c->rel_vel2 = ek_fw_load(rv[1]);
  }

  if (any_rest) sp_atomic_u32_store(any_restitution, 1u, SP_ATOMIC_RELAXED);
}

// Current separation of a point from its fixed anchors and the bodies' substep motion.
EK_PHYS_INLINE ek_fw_t ek_phys2d_current_sep_w4(const ek_phys2d_state_w4_t *bA, const ek_phys2d_state_w4_t *bB, ek_v2w_t dp, ek_v2w_t n,
                                            ek_v2w_t rA, ek_v2w_t rB, ek_fw_t base_sep) {
  ek_v2w_t qA = ek_phys2d_rot_w4(bA->dq, rA);
  ek_v2w_t qB = ek_phys2d_rot_w4(bB->dq, rB);
  ek_v2w_t ds = { ek_fw_add(dp.x, ek_fw_sub(qB.x, qA.x)), ek_fw_add(dp.y, ek_fw_sub(qB.y, qA.y)) };
  return ek_fw_add(ek_phys2d_dot_w4(n, ds), base_sep);
}

static void ek_phys2d_warm_start_w4(ek_phys2d_contact_w4_t *wide, u32 start, u32 count, ek_phys2d_body_state_t *states) {
  for (u32 i = start; i < start + count; i++) {
    ek_phys2d_contact_w4_t *c = wide + i;
    ek_phys2d_vel_w4_t bA = ek_phys2d_gather_vel_w4(states, c->index_a);
    ek_phys2d_vel_w4_t bB = ek_phys2d_gather_vel_w4(states, c->index_b);
    ek_fw_t tx = c->normal_y;
    ek_fw_t ty = ek_fw_sub(ek_fw_zero(), c->normal_x);

    for (u32 p = 0u; p < 2u; p++) {
      ek_v2w_t rA = p == 0u ? (ek_v2w_t){ c->anchor_a1_x, c->anchor_a1_y } : (ek_v2w_t){ c->anchor_a2_x, c->anchor_a2_y };
      ek_v2w_t rB = p == 0u ? (ek_v2w_t){ c->anchor_b1_x, c->anchor_b1_y } : (ek_v2w_t){ c->anchor_b2_x, c->anchor_b2_y };
      ek_fw_t nimp = p == 0u ? c->normal_impulse1 : c->normal_impulse2;
      ek_fw_t timp = p == 0u ? c->tangent_impulse1 : c->tangent_impulse2;
      ek_v2w_t P = { ek_fw_add(ek_fw_mul(nimp, c->normal_x), ek_fw_mul(timp, tx)),
                     ek_fw_add(ek_fw_mul(nimp, c->normal_y), ek_fw_mul(timp, ty)) };
      bA.w = ek_fw_mul_sub(bA.w, c->inv_ia, ek_phys2d_cross_w4(rA, P));
      bA.v.x = ek_fw_mul_sub(bA.v.x, c->inv_mass_a, P.x);
      bA.v.y = ek_fw_mul_sub(bA.v.y, c->inv_mass_a, P.y);
      bB.w = ek_fw_mul_add(bB.w, c->inv_ib, ek_phys2d_cross_w4(rB, P));
      bB.v.x = ek_fw_mul_add(bB.v.x, c->inv_mass_b, P.x);
      bB.v.y = ek_fw_mul_add(bB.v.y, c->inv_mass_b, P.y);
      if (p == 0u) c->total_normal_impulse1 = ek_fw_add(c->total_normal_impulse1, nimp);
      else c->total_normal_impulse2 = ek_fw_add(c->total_normal_impulse2, nimp);
    }

    bA.w = ek_fw_mul_sub(bA.w, c->inv_ia, c->rolling_impulse);
    bB.w = ek_fw_mul_add(bB.w, c->inv_ib, c->rolling_impulse);

    ek_phys2d_scatter_vel_w4(states, c->index_a, &bA);
    ek_phys2d_scatter_vel_w4(states, c->index_b, &bB);
  }
}

// Push: the normal constraint only, soft (overlap bias limited by the contact speed) or speculative.
static void ek_phys2d_push_contacts_w4(ek_phys2d_contact_w4_t *wide, u32 start, u32 count, ek_phys2d_body_state_t *states,
                                   f32 inv_h, f32 contact_speed) {
  ek_fw_t zero = ek_fw_zero();
  ek_fw_t one = ek_fw_splat(1.0f);
  ek_fw_t v_inv_h = ek_fw_splat(inv_h);
  ek_fw_t neg_speed = ek_fw_splat(-contact_speed);

  for (u32 i = start; i < start + count; i++) {
    ek_phys2d_contact_w4_t *c = wide + i;
    ek_phys2d_state_w4_t bA = ek_phys2d_gather_w4(states, c->index_a);
    ek_phys2d_state_w4_t bB = ek_phys2d_gather_w4(states, c->index_b);

    ek_fw_t bias_rate = ek_fw_mul(c->mass_scale, c->bias_rate);
    ek_v2w_t n = { c->normal_x, c->normal_y };
    ek_v2w_t dp = { ek_fw_sub(bB.dp.x, bA.dp.x), ek_fw_sub(bB.dp.y, bA.dp.y) };
    ek_v2w_t rA1 = { c->anchor_a1_x, c->anchor_a1_y }, rB1 = { c->anchor_b1_x, c->anchor_b1_y };
    ek_v2w_t rA2 = { c->anchor_a2_x, c->anchor_a2_y }, rB2 = { c->anchor_b2_x, c->anchor_b2_y };

    ek_fw_t bias1, mscale1, iscale1, bias2, mscale2, iscale2;
    {
      ek_fw_t s = ek_phys2d_current_sep_w4(&bA, &bB, dp, n, rA1, rB1, c->base_sep1);
      ek_fw_t separated = ek_fw_gt(s, zero);
      ek_fw_t overlap = ek_fw_max(ek_fw_mul(bias_rate, s), neg_speed);
      bias1 = ek_fw_select(separated, ek_fw_mul(s, v_inv_h), overlap);
      mscale1 = ek_fw_select(separated, one, c->mass_scale);
      iscale1 = ek_fw_select(separated, zero, c->impulse_scale);
    }
    {
      ek_fw_t s = ek_phys2d_current_sep_w4(&bA, &bB, dp, n, rA2, rB2, c->base_sep2);
      ek_fw_t separated = ek_fw_gt(s, zero);
      ek_fw_t overlap = ek_fw_max(ek_fw_mul(bias_rate, s), neg_speed);
      bias2 = ek_fw_select(separated, ek_fw_mul(s, v_inv_h), overlap);
      mscale2 = ek_fw_select(separated, one, c->mass_scale);
      iscale2 = ek_fw_select(separated, zero, c->impulse_scale);
    }

    ek_fw_t rnA1 = ek_phys2d_cross_w4(rA1, n), rnB1 = ek_phys2d_cross_w4(rB1, n);
    ek_fw_t rnA2 = ek_phys2d_cross_w4(rA2, n), rnB2 = ek_phys2d_cross_w4(rB2, n);
    ek_fw_t k21 = ek_fw_add(ek_fw_add(c->inv_mass_a, c->inv_mass_b),
                            ek_fw_add(ek_fw_mul(ek_fw_mul(c->inv_ia, rnA1), rnA2), ek_fw_mul(ek_fw_mul(c->inv_ib, rnB1), rnB2)));

    ek_fw_t dn = ek_phys2d_dot_w4((ek_v2w_t){ ek_fw_sub(bB.v.x, bA.v.x), ek_fw_sub(bB.v.y, bA.v.y) }, n);
    ek_fw_t vn1 = ek_fw_add(dn, ek_fw_sub(ek_fw_mul(bB.w, rnB1), ek_fw_mul(bA.w, rnA1)));
    ek_fw_t vn2 = ek_fw_add(dn, ek_fw_sub(ek_fw_mul(bB.w, rnB2), ek_fw_mul(bA.w, rnA2)));

    ek_fw_t neg1 = ek_fw_add(ek_fw_mul(c->normal_mass1, ek_fw_add(ek_fw_mul(mscale1, vn1), bias1)), ek_fw_mul(iscale1, c->normal_impulse1));
    ek_fw_t imp1 = ek_fw_max(ek_fw_neg(neg1), ek_fw_neg(c->normal_impulse1));
    c->normal_impulse1 = ek_fw_add(c->normal_impulse1, imp1);
    c->total_normal_impulse1 = ek_fw_add(c->total_normal_impulse1, imp1);

    vn2 = ek_fw_mul_add(vn2, k21, imp1);

    ek_fw_t neg2 = ek_fw_add(ek_fw_mul(c->normal_mass2, ek_fw_add(ek_fw_mul(mscale2, vn2), bias2)), ek_fw_mul(iscale2, c->normal_impulse2));
    ek_fw_t imp2 = ek_fw_max(ek_fw_neg(neg2), ek_fw_neg(c->normal_impulse2));
    c->normal_impulse2 = ek_fw_add(c->normal_impulse2, imp2);
    c->total_normal_impulse2 = ek_fw_add(c->total_normal_impulse2, imp2);

    ek_fw_t imp = ek_fw_add(imp1, imp2);
    ek_fw_t px = ek_fw_mul(imp, n.x), py = ek_fw_mul(imp, n.y);
    ek_fw_t angA = ek_fw_add(ek_fw_mul(imp1, rnA1), ek_fw_mul(imp2, rnA2));
    ek_fw_t angB = ek_fw_add(ek_fw_mul(imp1, rnB1), ek_fw_mul(imp2, rnB2));

    bA.v.x = ek_fw_mul_sub(bA.v.x, c->inv_mass_a, px);
    bA.v.y = ek_fw_mul_sub(bA.v.y, c->inv_mass_a, py);
    bA.w   = ek_fw_mul_sub(bA.w, c->inv_ia, angA);
    bB.v.x = ek_fw_mul_add(bB.v.x, c->inv_mass_b, px);
    bB.v.y = ek_fw_mul_add(bB.v.y, c->inv_mass_b, py);
    bB.w   = ek_fw_mul_add(bB.w, c->inv_ib, angB);

    ek_phys2d_scatter_w4(states, c->index_a, &bA);
    ek_phys2d_scatter_w4(states, c->index_b, &bB);
  }
}

// Solve (relax): the rigid normal constraint (speculative only), rolling resistance and friction, the two points
// coupled through the cross terms of the effective mass.
static void ek_phys2d_solve_contacts_w4(ek_phys2d_contact_w4_t *wide, u32 start, u32 count, ek_phys2d_body_state_t *states, f32 inv_h) {
  ek_fw_t zero = ek_fw_zero();
  ek_fw_t v_inv_h = ek_fw_splat(inv_h);

  for (u32 i = start; i < start + count; i++) {
    ek_phys2d_contact_w4_t *c = wide + i;
    ek_phys2d_state_w4_t bA = ek_phys2d_gather_w4(states, c->index_a);
    ek_phys2d_state_w4_t bB = ek_phys2d_gather_w4(states, c->index_b);

    ek_v2w_t n = { c->normal_x, c->normal_y };
    ek_v2w_t t = { n.y, ek_fw_neg(n.x) };
    ek_v2w_t dp = { ek_fw_sub(bB.dp.x, bA.dp.x), ek_fw_sub(bB.dp.y, bA.dp.y) };
    ek_v2w_t rA1 = { c->anchor_a1_x, c->anchor_a1_y }, rB1 = { c->anchor_b1_x, c->anchor_b1_y };
    ek_v2w_t rA2 = { c->anchor_a2_x, c->anchor_a2_y }, rB2 = { c->anchor_b2_x, c->anchor_b2_y };

    ek_fw_t bias1 = ek_fw_max(zero, ek_fw_mul(ek_phys2d_current_sep_w4(&bA, &bB, dp, n, rA1, rB1, c->base_sep1), v_inv_h));
    ek_fw_t bias2 = ek_fw_max(zero, ek_fw_mul(ek_phys2d_current_sep_w4(&bA, &bB, dp, n, rA2, rB2, c->base_sep2), v_inv_h));

    ek_fw_t iA = c->inv_ia, iB = c->inv_ib;
    ek_fw_t rnA1 = ek_phys2d_cross_w4(rA1, n), rnB1 = ek_phys2d_cross_w4(rB1, n);
    ek_fw_t rnA2 = ek_phys2d_cross_w4(rA2, n), rnB2 = ek_phys2d_cross_w4(rB2, n);
    ek_fw_t rtA1 = ek_phys2d_cross_w4(rA1, t), rtB1 = ek_phys2d_cross_w4(rB1, t);
    ek_fw_t rtA2 = ek_phys2d_cross_w4(rA2, t), rtB2 = ek_phys2d_cross_w4(rB2, t);

    ek_fw_t wnA1 = ek_fw_mul(iA, rnA1), wnB1 = ek_fw_mul(iB, rnB1);
    ek_fw_t wnA2 = ek_fw_mul(iA, rnA2), wnB2 = ek_fw_mul(iB, rnB2);
    ek_fw_t wtA1 = ek_fw_mul(iA, rtA1), wtB1 = ek_fw_mul(iB, rtB1);

    ek_fw_t inv_mass = ek_fw_add(c->inv_mass_a, c->inv_mass_b);
    ek_fw_t k21 = ek_fw_add(inv_mass, ek_fw_add(ek_fw_mul(wnA1, rnA2), ek_fw_mul(wnB1, rnB2)));
    ek_fw_t k31 = ek_fw_add(ek_fw_mul(wnA1, rtA1), ek_fw_mul(wnB1, rtB1));
    ek_fw_t k32 = ek_fw_add(ek_fw_mul(wnA2, rtA1), ek_fw_mul(wnB2, rtB1));
    ek_fw_t k41 = ek_fw_add(ek_fw_mul(wnA1, rtA2), ek_fw_mul(wnB1, rtB2));
    ek_fw_t k42 = ek_fw_add(ek_fw_mul(wnA2, rtA2), ek_fw_mul(wnB2, rtB2));
    ek_fw_t k43 = ek_fw_add(inv_mass, ek_fw_add(ek_fw_mul(wtA1, rtA2), ek_fw_mul(wtB1, rtB2)));

    ek_v2w_t dv = { ek_fw_sub(bB.v.x, bA.v.x), ek_fw_sub(bB.v.y, bA.v.y) };
    ek_fw_t dn = ek_phys2d_dot_w4(dv, n);
    ek_fw_t dt = ek_fw_sub(ek_phys2d_dot_w4(dv, t), c->tangent_speed);

    ek_fw_t vn1 = ek_fw_add(dn, ek_fw_sub(ek_fw_mul(bB.w, rnB1), ek_fw_mul(bA.w, rnA1)));
    ek_fw_t vn2 = ek_fw_add(dn, ek_fw_sub(ek_fw_mul(bB.w, rnB2), ek_fw_mul(bA.w, rnA2)));
    ek_fw_t vt1 = ek_fw_add(dt, ek_fw_sub(ek_fw_mul(bB.w, rtB1), ek_fw_mul(bA.w, rtA1)));
    ek_fw_t vt2 = ek_fw_add(dt, ek_fw_sub(ek_fw_mul(bB.w, rtB2), ek_fw_mul(bA.w, rtA2)));

    ek_fw_t nimp1 = ek_fw_max(ek_fw_neg(ek_fw_mul(c->normal_mass1, ek_fw_add(vn1, bias1))), ek_fw_neg(c->normal_impulse1));
    c->normal_impulse1 = ek_fw_add(c->normal_impulse1, nimp1);
    c->total_normal_impulse1 = ek_fw_add(c->total_normal_impulse1, nimp1);

    vn2 = ek_fw_mul_add(vn2, k21, nimp1);

    ek_fw_t nimp2 = ek_fw_max(ek_fw_neg(ek_fw_mul(c->normal_mass2, ek_fw_add(vn2, bias2))), ek_fw_neg(c->normal_impulse2));
    c->normal_impulse2 = ek_fw_add(c->normal_impulse2, nimp2);
    c->total_normal_impulse2 = ek_fw_add(c->total_normal_impulse2, nimp2);

    vt1 = ek_fw_mul_add(ek_fw_mul_add(vt1, k31, nimp1), k32, nimp2);
    vt2 = ek_fw_mul_add(ek_fw_mul_add(vt2, k41, nimp1), k42, nimp2);

    ek_fw_t angA = ek_fw_add(ek_fw_mul(nimp1, rnA1), ek_fw_mul(nimp2, rnA2));
    ek_fw_t angB = ek_fw_add(ek_fw_mul(nimp1, rnB1), ek_fw_mul(nimp2, rnB2));

    // Rolling resistance (skipped when every lane has none).
    if (ek_fw_any_ne_zero(c->rolling_resistance)) {
      ek_fw_t rel_w = ek_fw_sub(ek_fw_sub(bA.w, bB.w), ek_fw_add(ek_fw_mul(ek_fw_add(wnA1, wnB1), nimp1),
                                                                 ek_fw_mul(ek_fw_add(wnA2, wnB2), nimp2)));
      ek_fw_t k = ek_fw_add(iA, iB);
      ek_fw_t delta = ek_fw_select(ek_fw_gt(k, zero), ek_fw_div(rel_w, k), zero);
      ek_fw_t lambda = c->rolling_impulse;
      ek_fw_t max_lambda = ek_fw_mul(c->rolling_resistance, ek_fw_add(c->normal_impulse1, c->normal_impulse2));
      c->rolling_impulse = ek_phys2d_sym_clamp_w4(ek_fw_add(lambda, delta), max_lambda);
      delta = ek_fw_sub(c->rolling_impulse, lambda);

      ek_fw_t wtA2 = ek_fw_mul(iA, rtA2), wtB2 = ek_fw_mul(iB, rtB2);
      vt1 = ek_fw_mul_add(vt1, ek_fw_add(wtA1, wtB1), delta);
      vt2 = ek_fw_mul_add(vt2, ek_fw_add(wtA2, wtB2), delta);
      angA = ek_fw_add(angA, delta);
      angB = ek_fw_add(angB, delta);
    }

    ek_fw_t max_f1 = ek_fw_mul(c->friction, c->normal_impulse1);
    ek_fw_t timp1 = ek_fw_neg(ek_fw_mul(c->tangent_mass1, vt1));
    timp1 = ek_fw_max(ek_fw_sub(ek_fw_neg(max_f1), c->tangent_impulse1), ek_fw_min(timp1, ek_fw_sub(max_f1, c->tangent_impulse1)));
    c->tangent_impulse1 = ek_fw_add(c->tangent_impulse1, timp1);

    vt2 = ek_fw_mul_add(vt2, k43, timp1);

    ek_fw_t max_f2 = ek_fw_mul(c->friction, c->normal_impulse2);
    ek_fw_t timp2 = ek_fw_neg(ek_fw_mul(c->tangent_mass2, vt2));
    timp2 = ek_fw_max(ek_fw_sub(ek_fw_neg(max_f2), c->tangent_impulse2), ek_fw_min(timp2, ek_fw_sub(max_f2, c->tangent_impulse2)));
    c->tangent_impulse2 = ek_fw_add(c->tangent_impulse2, timp2);

    angA = ek_fw_add(angA, ek_fw_add(ek_fw_mul(timp1, rtA1), ek_fw_mul(timp2, rtA2)));
    angB = ek_fw_add(angB, ek_fw_add(ek_fw_mul(timp1, rtB1), ek_fw_mul(timp2, rtB2)));

    ek_fw_t n_imp = ek_fw_add(nimp1, nimp2);
    ek_fw_t t_imp = ek_fw_add(timp1, timp2);
    ek_fw_t px = ek_fw_add(ek_fw_mul(n_imp, n.x), ek_fw_mul(t_imp, t.x));
    ek_fw_t py = ek_fw_add(ek_fw_mul(n_imp, n.y), ek_fw_mul(t_imp, t.y));

    bA.v.x = ek_fw_mul_sub(bA.v.x, c->inv_mass_a, px);
    bA.v.y = ek_fw_mul_sub(bA.v.y, c->inv_mass_a, py);
    bA.w   = ek_fw_mul_sub(bA.w, iA, angA);
    bB.v.x = ek_fw_mul_add(bB.v.x, c->inv_mass_b, px);
    bB.v.y = ek_fw_mul_add(bB.v.y, c->inv_mass_b, py);
    bB.w   = ek_fw_mul_add(bB.w, iB, angB);

    ek_phys2d_scatter_w4(states, c->index_a, &bA);
    ek_phys2d_scatter_w4(states, c->index_b, &bB);
  }
}

// Restitution: Poisson-style, with an allowance so no energy is gained.
static void ek_phys2d_apply_restitution_w4(ek_phys2d_contact_w4_t *wide, u32 start, u32 count, ek_phys2d_body_state_t *states,
                                       f32 inv_h, f32 threshold, bool propagate) {
  ek_fw_t zero = ek_fw_zero();
  ek_fw_t v_inv_h = ek_fw_splat(inv_h);
  ek_fw_t neg_thresh = ek_fw_splat(-threshold);

  for (u32 i = start; i < start + count; i++) {
    ek_phys2d_contact_w4_t *c = wide + i;
    if (!propagate && !ek_fw_any_ne_zero(c->restitution)) continue;

    ek_phys2d_state_w4_t bA = ek_phys2d_gather_w4(states, c->index_a);
    ek_phys2d_state_w4_t bB = ek_phys2d_gather_w4(states, c->index_b);

    ek_fw_t rest_mask = ek_fw_gt(c->restitution, zero);
    ek_v2w_t n = { c->normal_x, c->normal_y };
    ek_v2w_t dp = { ek_fw_sub(bB.dp.x, bA.dp.x), ek_fw_sub(bB.dp.y, bA.dp.y) };

    for (u32 p = 0u; p < 2u; p++) {
      ek_v2w_t rA = p == 0u ? (ek_v2w_t){ c->anchor_a1_x, c->anchor_a1_y } : (ek_v2w_t){ c->anchor_a2_x, c->anchor_a2_y };
      ek_v2w_t rB = p == 0u ? (ek_v2w_t){ c->anchor_b1_x, c->anchor_b1_y } : (ek_v2w_t){ c->anchor_b2_x, c->anchor_b2_y };
      ek_fw_t *nimp = p == 0u ? &c->normal_impulse1 : &c->normal_impulse2;
      ek_fw_t *total = p == 0u ? &c->total_normal_impulse1 : &c->total_normal_impulse2;
      ek_fw_t *rimp = p == 0u ? &c->rest_impulse1 : &c->rest_impulse2;
      ek_fw_t rel_vel = p == 0u ? c->rel_vel1 : c->rel_vel2;
      ek_fw_t base_sep = p == 0u ? c->base_sep1 : c->base_sep2;
      ek_fw_t nmass = p == 0u ? c->normal_mass1 : c->normal_mass2;
      if (!propagate) nmass = ek_fw_select(rest_mask, nmass, zero);

      ek_fw_t compression = ek_fw_sub(*total, *rimp);
      ek_fw_t armed = ek_fw_and(ek_fw_and(rest_mask, ek_fw_lt(rel_vel, neg_thresh)), ek_fw_gt(compression, zero));

      ek_fw_t s = ek_phys2d_current_sep_w4(&bA, &bB, dp, n, rA, rB, base_sep);
      ek_fw_t spec_bias = ek_fw_max(zero, ek_fw_mul(s, v_inv_h));
      ek_fw_t bias = ek_fw_select(armed, ek_fw_mul(c->restitution, rel_vel), spec_bias);

      ek_fw_t dvx = ek_fw_sub(ek_fw_sub(bB.v.x, ek_fw_mul(bB.w, rB.y)), ek_fw_sub(bA.v.x, ek_fw_mul(bA.w, rA.y)));
      ek_fw_t dvy = ek_fw_sub(ek_fw_add(bB.v.y, ek_fw_mul(bB.w, rB.x)), ek_fw_add(bA.v.y, ek_fw_mul(bA.w, rA.x)));
      ek_fw_t vn = ek_fw_add(ek_fw_mul(dvx, n.x), ek_fw_mul(dvy, n.y));

      ek_fw_t neg = ek_fw_mul(nmass, ek_fw_add(vn, bias));
      ek_fw_t new_imp = ek_fw_max(ek_fw_sub(*nimp, neg), zero);
      ek_fw_t imp = ek_fw_sub(new_imp, *nimp);

      ek_fw_t approach = ek_fw_min(ek_fw_max(ek_fw_neg(ek_fw_mul(nmass, vn)), zero), ek_fw_max(imp, zero));
      ek_fw_t allowance = ek_fw_sub(ek_fw_mul(c->restitution, ek_fw_add(compression, approach)), *rimp);
      ek_fw_t max_imp = ek_fw_add(approach, ek_fw_max(allowance, zero));
      imp = ek_fw_select(armed, ek_fw_min(imp, max_imp), imp);

      *nimp = ek_fw_add(*nimp, imp);
      *rimp = ek_fw_add(*rimp, ek_fw_sub(imp, approach));
      *total = ek_fw_add(*total, imp);

      ek_fw_t px = ek_fw_mul(imp, n.x), py = ek_fw_mul(imp, n.y);
      bA.v.x = ek_fw_mul_sub(bA.v.x, c->inv_mass_a, px);
      bA.v.y = ek_fw_mul_sub(bA.v.y, c->inv_mass_a, py);
      bA.w   = ek_fw_mul_sub(bA.w, c->inv_ia, ek_fw_sub(ek_fw_mul(rA.x, py), ek_fw_mul(rA.y, px)));
      bB.v.x = ek_fw_mul_add(bB.v.x, c->inv_mass_b, px);
      bB.v.y = ek_fw_mul_add(bB.v.y, c->inv_mass_b, py);
      bB.w   = ek_fw_mul_add(bB.w, c->inv_ib, ek_fw_sub(ek_fw_mul(rB.x, py), ek_fw_mul(rB.y, px)));
    }

    ek_phys2d_scatter_w4(states, c->index_a, &bA);
    ek_phys2d_scatter_w4(states, c->index_b, &bB);
  }
}

static bool ek_phys2d_store_impulses_w4(const ek_phys2d_world_t *w, ek_phys2d_contact_sim_t *sims, u32 sim_count,
                                    const ek_phys2d_contact_w4_t *wide, u32 wide_start, u32 wide_count,
                                    ek_phys_bitset_t *hit_bits) {
  f32 neg_hit_thresh = -w->hit_event_threshold;
  bool any_hit = false;
  for (u32 wi = wide_start; wi < wide_start + wide_count; wi++) {
    const ek_phys2d_contact_w4_t *c = wide + wi;
    f32 ni1[EK_PHYS_SIMD_WIDTH], ti1[EK_PHYS_SIMD_WIDTH], tni1[EK_PHYS_SIMD_WIDTH];
    f32 ni2[EK_PHYS_SIMD_WIDTH], ti2[EK_PHYS_SIMD_WIDTH], tni2[EK_PHYS_SIMD_WIDTH], rimp[EK_PHYS_SIMD_WIDTH];
    ek_fw_store(ni1, c->normal_impulse1);
    ek_fw_store(ti1, c->tangent_impulse1);
    ek_fw_store(tni1, c->total_normal_impulse1);
    ek_fw_store(ni2, c->normal_impulse2);
    ek_fw_store(ti2, c->tangent_impulse2);
    ek_fw_store(tni2, c->total_normal_impulse2);
    ek_fw_store(rimp, c->rolling_impulse);

    u32 base = wi * EK_PHYS_SIMD_WIDTH;
    for (u32 lane = 0u; lane < EK_PHYS_SIMD_WIDTH; lane++) {
      u32 si = base + lane;
      if (si >= sim_count) continue;
      ek_phys2d_contact_sim_t *cs = sims + si;
      ek_phys2d_manifold_t *m = &cs->manifold;
      m->rolling_impulse = rimp[lane];
      if (m->point_count > 0u) {
        m->points[0].normal_impulse = ni1[lane];
        m->points[0].tangent_impulse = ti1[lane];
        m->points[0].total_normal_impulse = tni1[lane];
      }
      if (m->point_count > 1u) {
        m->points[1].normal_impulse = ni2[lane];
        m->points[1].tangent_impulse = ti2[lane];
        m->points[1].total_normal_impulse = tni2[lane];
      }
      if (cs->sim_flags & EK_PHYS2D_SIM_ENABLE_HIT_EVENT) {
        for (u32 p = 0u; p < m->point_count; p++) {
          if (m->points[p].normal_velocity < neg_hit_thresh && m->points[p].total_normal_impulse > 0.0f) {
            ek_phys_bitset_set(hit_bits, (u32)cs->contact_id);
            any_hit = true;
            break;
          }
        }
      }
    }
  }
  return any_hit;
}

// ---------------------------------------------------------------------------
// Scalar Overflow Contact Solver (color 23, serial)

static void ek_phys2d_prepare_contacts_overflow(const ek_phys2d_world_t *w, ek_phys2d_graph_color_t *col,
                                            const ek_phys2d_body_state_t *states, ek_phys_softness_t contact_soft,
                                            ek_phys_softness_t static_soft, sp_atomic_u32_t *any_restitution) {
  u32 n = col->contact_sims.count;
  ek_phys2d_contact_sim_t *sims = col->contact_sims.data;
  ek_phys2d_contact_constraint_t *cons = col->overflow_constraints;
  f32 warm_scale = w->enable_warm_starting ? 1.0f : 0.0f;
  f32 toi_sep_floor = EK_PHYS2D_TOI_RIGID_SEP(w->length_units_per_meter);
  f32 toi_sep_limit = EK_PHYS2D_TOI_RIGID_SEP_LIMIT(w->length_units_per_meter);
  bool local_rest = false;

  for (u32 i = 0u; i < n; i++) {
    ek_phys2d_contact_sim_t *cs = sims + i;
    ek_phys2d_manifold_t *m = &cs->manifold;
    ek_phys2d_contact_constraint_t *con = cons + i;

    s32 idx_a = ek_phys2d_decode_awake_idx(cs->encoded_body_sim_a);
    s32 idx_b = ek_phys2d_decode_awake_idx(cs->encoded_body_sim_b);
    con->index_a = idx_a + 1;
    con->index_b = idx_b + 1;
    con->normal = m->normal;
    con->friction = cs->friction;
    con->restitution = cs->restitution;
    con->rolling_resistance = cs->rolling_resistance;
    con->rolling_impulse = warm_scale * m->rolling_impulse;
    con->tangent_speed = cs->tangent_speed;
    con->point_count = m->point_count;

    f32 mA = cs->inv_mass_a, iA = cs->inv_ia;
    f32 mB = cs->inv_mass_b, iB = cs->inv_ib;
    con->inv_mass_a = mA; con->inv_ia = iA;
    con->inv_mass_b = mB; con->inv_ib = iB;
    con->rolling_mass = (iA + iB) > 0.0f ? 1.0f / (iA + iB) : 0.0f;
    con->softness = (idx_a == EK_PHYS2D_NULL_INDEX || idx_b == EK_PHYS2D_NULL_INDEX) ? static_soft : contact_soft;

    bool have_rest = cs->restitution > 0.0f;
    bool sample_vel = have_rest || ((cs->sim_flags & EK_PHYS2D_SIM_ENABLE_HIT_EVENT) != 0u);
    if (have_rest) local_rest = true;

    ek_vec2_t vA = { 0.0f, 0.0f }, vB = { 0.0f, 0.0f };
    f32 wA = 0.0f, wB = 0.0f;
    if (sample_vel) {
      if (idx_a >= 0) { vA = states[idx_a].linear_velocity; wA = states[idx_a].angular_velocity; }
      if (idx_b >= 0) { vB = states[idx_b].linear_velocity; wB = states[idx_b].angular_velocity; }
    }

    ek_vec2_t normal = con->normal;
    ek_vec2_t tangent = ek_phys2d_right_perp(normal);
    f32 sep_floor = (cs->sim_flags & EK_PHYS2D_SIM_HAD_TOI) ? toi_sep_floor : -FLT_MAX;

    for (u32 j = 0u; j < m->point_count; j++) {
      ek_phys2d_manifold_point_t *mp = &m->points[j];
      ek_phys2d_contact_point_constraint_t *cp = &con->points[j];
      cp->normal_impulse = warm_scale * mp->normal_impulse;
      cp->tangent_impulse = warm_scale * mp->tangent_impulse;
      cp->total_normal_impulse = 0.0f;
      cp->restitution_impulse = 0.0f;
      cp->anchor_a = mp->anchor_a;
      cp->anchor_b = mp->anchor_b;

      f32 s = mp->separation;
      if (s > toi_sep_limit) s = ek_phys_maxf(s, sep_floor);
      cp->base_separation = s - ek_vec2_dot(ek_vec2_sub(mp->anchor_b, mp->anchor_a), normal);

      f32 rnA = ek_phys2d_cross(mp->anchor_a, normal), rnB = ek_phys2d_cross(mp->anchor_b, normal);
      f32 kn = mA + mB + iA * rnA * rnA + iB * rnB * rnB;
      cp->normal_mass = kn > 0.0f ? 1.0f / kn : 0.0f;
      f32 rtA = ek_phys2d_cross(mp->anchor_a, tangent), rtB = ek_phys2d_cross(mp->anchor_b, tangent);
      f32 kt = mA + mB + iA * rtA * rtA + iB * rtB * rtB;
      cp->tangent_mass = kt > 0.0f ? 1.0f / kt : 0.0f;

      if (sample_vel) {
        ek_vec2_t vrA = ek_vec2_add(vA, ek_phys2d_cross_sv(wA, mp->anchor_a));
        ek_vec2_t vrB = ek_vec2_add(vB, ek_phys2d_cross_sv(wB, mp->anchor_b));
        f32 vn = ek_vec2_dot(normal, ek_vec2_sub(vrB, vrA));
        cp->relative_velocity = vn;
        mp->normal_velocity = vn;
      } else {
        cp->relative_velocity = 0.0f;
        mp->normal_velocity = 0.0f;
      }
    }
  }
  if (local_rest) sp_atomic_u32_store(any_restitution, 1u, SP_ATOMIC_RELAXED);
}

static void ek_phys2d_warm_start_overflow(ek_phys2d_graph_color_t *col, ek_phys2d_body_state_t *states) {
  u32 n = col->contact_sims.count;
  ek_phys2d_contact_constraint_t *cons = col->overflow_constraints;
  ek_phys2d_body_state_t dummy = ek_phys2d_identity_body_state;

  for (u32 i = 0u; i < n; i++) {
    ek_phys2d_contact_constraint_t *con = cons + i;
    ek_phys2d_body_state_t *sA = con->index_a == 0 ? &dummy : &states[con->index_a - 1];
    ek_phys2d_body_state_t *sB = con->index_b == 0 ? &dummy : &states[con->index_b - 1];
    ek_vec2_t vA = sA->linear_velocity, vB = sB->linear_velocity;
    f32 wA = sA->angular_velocity, wB = sB->angular_velocity;
    ek_vec2_t normal = con->normal, tangent = ek_phys2d_right_perp(normal);

    for (u32 j = 0u; j < con->point_count; j++) {
      ek_phys2d_contact_point_constraint_t *cp = &con->points[j];
      ek_vec2_t P = ek_vec2_add((ek_vec2_t){ cp->normal_impulse * normal.x, cp->normal_impulse * normal.y },
                                (ek_vec2_t){ cp->tangent_impulse * tangent.x, cp->tangent_impulse * tangent.y });
      cp->total_normal_impulse += cp->normal_impulse;
      wA -= con->inv_ia * ek_phys2d_cross(cp->anchor_a, P);
      vA = ek_phys2d_mul_sub(vA, con->inv_mass_a, P);
      wB += con->inv_ib * ek_phys2d_cross(cp->anchor_b, P);
      vB = ek_phys2d_mul_add(vB, con->inv_mass_b, P);
    }
    wA -= con->inv_ia * con->rolling_impulse;
    wB += con->inv_ib * con->rolling_impulse;

    if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sA->linear_velocity = vA; sA->angular_velocity = wA; }
    if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sB->linear_velocity = vB; sB->angular_velocity = wB; }
  }
}

// The overflow color: Box2D's scalar contact solver (contact_solver.c), operation for operation.
static void ek_phys2d_push_overflow(ek_phys2d_graph_color_t *col, ek_phys2d_body_state_t *states, f32 inv_h, f32 contact_speed) {
  u32 n = col->contact_sims.count;
  ek_phys2d_contact_constraint_t *cons = col->overflow_constraints;
  ek_phys2d_body_state_t dummy = ek_phys2d_identity_body_state;

  for (u32 i = 0u; i < n; i++) {
    ek_phys2d_contact_constraint_t *con = cons + i;
    f32 mA = con->inv_mass_a, iA = con->inv_ia, mB = con->inv_mass_b, iB = con->inv_ib;
    ek_phys2d_body_state_t *sA = con->index_a == 0 ? &dummy : &states[con->index_a - 1];
    ek_phys2d_body_state_t *sB = con->index_b == 0 ? &dummy : &states[con->index_b - 1];
    ek_vec2_t vA = sA->linear_velocity, vB = sB->linear_velocity;
    f32 wA = sA->angular_velocity, wB = sB->angular_velocity;
    ek_vec2_t dp = ek_vec2_sub(sB->delta_position, sA->delta_position);
    ek_vec2_t normal = con->normal;
    f32 vnc = ek_vec2_dot(ek_vec2_sub(vB, vA), normal);

    f32 rnA[2], rnB[2];
    f32 impulses[2] = { 0.0f, 0.0f };
    f32 normal_impulse = 0.0f, angular_a = 0.0f, angular_b = 0.0f;
    for (u32 j = 0u; j < con->point_count; j++) {
      ek_phys2d_contact_point_constraint_t *cp = &con->points[j];
      ek_vec2_t rA = cp->anchor_a, rB = cp->anchor_b;
      ek_vec2_t ds = ek_vec2_add(dp, ek_vec2_sub(ek_phys2d_rot_vec(sB->delta_rotation, rB), ek_phys2d_rot_vec(sA->delta_rotation, rA)));
      f32 s = cp->base_separation + ek_vec2_dot(ds, normal);
      f32 bias, mscale, iscale;
      if (s > 0.0f) {
        bias = s * inv_h; mscale = 1.0f; iscale = 0.0f;
      } else {
        bias = ek_phys_maxf(con->softness.mass_scale * con->softness.bias_rate * s, -contact_speed);
        mscale = con->softness.mass_scale;
        iscale = con->softness.impulse_scale;
      }
      rnA[j] = ek_phys2d_cross(rA, normal);
      rnB[j] = ek_phys2d_cross(rB, normal);
      f32 vn = vnc + wB * rnB[j] - wA * rnA[j];
      for (u32 k = 0u; k < j; k++) vn += (mA + mB + iA * rnA[k] * rnA[j] + iB * rnB[k] * rnB[j]) * impulses[k];

      f32 imp = ek_phys_maxf(-cp->normal_mass * (mscale * vn + bias) - iscale * cp->normal_impulse, -cp->normal_impulse);
      cp->normal_impulse += imp;
      cp->total_normal_impulse += imp;
      impulses[j] = imp;
      normal_impulse += imp;
      angular_a += imp * rnA[j];
      angular_b += imp * rnB[j];
    }

    ek_vec2_t P = { normal_impulse * normal.x, normal_impulse * normal.y };
    vA = ek_phys2d_mul_sub(vA, mA, P);
    wA -= iA * angular_a;
    vB = ek_phys2d_mul_add(vB, mB, P);
    wB += iB * angular_b;

    if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sA->linear_velocity = vA; sA->angular_velocity = wA; }
    if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sB->linear_velocity = vB; sB->angular_velocity = wB; }
  }
}

static void ek_phys2d_solve_overflow(ek_phys2d_graph_color_t *col, ek_phys2d_body_state_t *states, f32 inv_h) {
  u32 n = col->contact_sims.count;
  ek_phys2d_contact_constraint_t *cons = col->overflow_constraints;
  ek_phys2d_body_state_t dummy = ek_phys2d_identity_body_state;

  for (u32 i = 0u; i < n; i++) {
    ek_phys2d_contact_constraint_t *con = cons + i;
    f32 mA = con->inv_mass_a, iA = con->inv_ia, mB = con->inv_mass_b, iB = con->inv_ib;
    ek_phys2d_body_state_t *sA = con->index_a == 0 ? &dummy : &states[con->index_a - 1];
    ek_phys2d_body_state_t *sB = con->index_b == 0 ? &dummy : &states[con->index_b - 1];
    ek_vec2_t vA = sA->linear_velocity, vB = sB->linear_velocity;
    f32 wA = sA->angular_velocity, wB = sB->angular_velocity;
    ek_vec2_t dp = ek_vec2_sub(sB->delta_position, sA->delta_position);
    ek_vec2_t normal = con->normal, tangent = ek_phys2d_right_perp(normal);
    f32 friction = con->friction;
    u32 pc = con->point_count;
    f32 total_normal_impulse = 0.0f;

    ek_vec2_t dv = ek_vec2_sub(vB, vA);
    f32 vnc = ek_vec2_dot(dv, normal);
    f32 vtc = ek_vec2_dot(dv, tangent) - con->tangent_speed;
    f32 normal_impulses[2] = { 0.0f, 0.0f };
    f32 tangent_impulses[2] = { 0.0f, 0.0f };

    f32 rnA[2], rnB[2], rtA[2], rtB[2];
    for (u32 j = 0u; j < pc; j++) {
      const ek_phys2d_contact_point_constraint_t *cp = &con->points[j];
      rnA[j] = ek_phys2d_cross(cp->anchor_a, normal);
      rnB[j] = ek_phys2d_cross(cp->anchor_b, normal);
      rtA[j] = ek_phys2d_cross(cp->anchor_a, tangent);
      rtB[j] = ek_phys2d_cross(cp->anchor_b, tangent);
    }

    for (u32 j = 0u; j < pc; j++) {
      ek_phys2d_contact_point_constraint_t *cp = &con->points[j];
      ek_vec2_t rA = cp->anchor_a, rB = cp->anchor_b;
      ek_vec2_t ds = ek_vec2_add(dp, ek_vec2_sub(ek_phys2d_rot_vec(sB->delta_rotation, rB), ek_phys2d_rot_vec(sA->delta_rotation, rA)));
      f32 s = cp->base_separation + ek_vec2_dot(ds, normal);
      f32 bias = s > 0.0f ? s * inv_h : 0.0f;
      f32 vn = vnc + wB * rnB[j] - wA * rnA[j];
      for (u32 k = 0u; k < j; k++) vn += (mA + mB + iA * rnA[k] * rnA[j] + iB * rnB[k] * rnB[j]) * normal_impulses[k];
      f32 imp = ek_phys_maxf(-cp->normal_mass * (vn + bias), -cp->normal_impulse);
      cp->normal_impulse += imp;
      cp->total_normal_impulse += imp;
      normal_impulses[j] = imp;
      total_normal_impulse += cp->normal_impulse;
    }

    // Rolling resistance
    f32 rolling_impulse;
    {
      f32 cdot = wB - wA;
      for (u32 j = 0u; j < pc; j++) cdot += (iA * rnA[j] + iB * rnB[j]) * normal_impulses[j];
      f32 lambda = con->rolling_impulse;
      f32 max_lambda = con->rolling_resistance * total_normal_impulse;
      con->rolling_impulse = ek_phys_clampf(lambda - con->rolling_mass * cdot, -max_lambda, max_lambda);
      rolling_impulse = con->rolling_impulse - lambda;
    }

    // Friction
    for (u32 j = 0u; j < pc; j++) {
      ek_phys2d_contact_point_constraint_t *cp = &con->points[j];
      f32 vt = vtc + wB * rtB[j] - wA * rtA[j] + (iA * rtA[j] + iB * rtB[j]) * rolling_impulse;
      for (u32 k = 0u; k < pc; k++) vt += (iA * rtA[j] * rnA[k] + iB * rtB[j] * rnB[k]) * normal_impulses[k];
      for (u32 k = 0u; k < j; k++) vt += (mA + mB + iA * rtA[k] * rtA[j] + iB * rtB[k] * rtB[j]) * tangent_impulses[k];
      f32 max_friction = friction * cp->normal_impulse;
      f32 imp = ek_phys_clampf(-cp->tangent_mass * vt, -max_friction - cp->tangent_impulse, max_friction - cp->tangent_impulse);
      cp->tangent_impulse += imp;
      tangent_impulses[j] = imp;
    }

    f32 normal_impulse = 0.0f, tangent_impulse = 0.0f;
    f32 angular_a = rolling_impulse, angular_b = rolling_impulse;
    for (u32 j = 0u; j < pc; j++) {
      normal_impulse += normal_impulses[j];
      tangent_impulse += tangent_impulses[j];
      angular_a += normal_impulses[j] * rnA[j] + tangent_impulses[j] * rtA[j];
      angular_b += normal_impulses[j] * rnB[j] + tangent_impulses[j] * rtB[j];
    }

    ek_vec2_t P = ek_vec2_add((ek_vec2_t){ normal_impulse * normal.x, normal_impulse * normal.y },
                              (ek_vec2_t){ tangent_impulse * tangent.x, tangent_impulse * tangent.y });
    vA = ek_phys2d_mul_sub(vA, mA, P);
    wA -= iA * angular_a;
    vB = ek_phys2d_mul_add(vB, mB, P);
    wB += iB * angular_b;

    if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sA->linear_velocity = vA; sA->angular_velocity = wA; }
    if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sB->linear_velocity = vB; sB->angular_velocity = wB; }
  }
}

static void ek_phys2d_apply_restitution_overflow(ek_phys2d_graph_color_t *col, ek_phys2d_body_state_t *states,
                                             f32 inv_h, f32 threshold, bool propagate) {
  u32 n = col->contact_sims.count;
  ek_phys2d_contact_constraint_t *cons = col->overflow_constraints;
  ek_phys2d_body_state_t dummy = ek_phys2d_identity_body_state;

  for (u32 i = 0u; i < n; i++) {
    ek_phys2d_contact_constraint_t *con = cons + i;
    if (!propagate && con->restitution == 0.0f) continue;

    f32 mA = con->inv_mass_a, iA = con->inv_ia, mB = con->inv_mass_b, iB = con->inv_ib;
    ek_phys2d_body_state_t *sA = con->index_a == 0 ? &dummy : &states[con->index_a - 1];
    ek_phys2d_body_state_t *sB = con->index_b == 0 ? &dummy : &states[con->index_b - 1];
    ek_vec2_t vA = sA->linear_velocity, vB = sB->linear_velocity;
    f32 wA = sA->angular_velocity, wB = sB->angular_velocity;
    ek_vec2_t dp = ek_vec2_sub(sB->delta_position, sA->delta_position);
    ek_vec2_t normal = con->normal;
    f32 restitution = con->restitution;

    for (u32 j = 0u; j < con->point_count; j++) {
      ek_phys2d_contact_point_constraint_t *cp = &con->points[j];
      ek_vec2_t rA = cp->anchor_a, rB = cp->anchor_b;
      // The total normal impulse is 0 for speculative points.
      f32 compression = cp->total_normal_impulse - cp->restitution_impulse;
      bool armed = restitution > 0.0f && cp->relative_velocity < -threshold && compression > 0.0f;
      f32 bias;
      if (armed) {
        bias = restitution * cp->relative_velocity;
      } else {
        ek_vec2_t ds = ek_vec2_add(dp, ek_vec2_sub(ek_phys2d_rot_vec(sB->delta_rotation, rB), ek_phys2d_rot_vec(sA->delta_rotation, rA)));
        f32 s = cp->base_separation + ek_vec2_dot(ds, normal);
        bias = s > 0.0f ? s * inv_h : 0.0f;
      }

      ek_vec2_t vrA = ek_vec2_add(vA, ek_phys2d_cross_sv(wA, rA));
      ek_vec2_t vrB = ek_vec2_add(vB, ek_phys2d_cross_sv(wB, rB));
      f32 vn = ek_vec2_dot(ek_vec2_sub(vrB, vrA), normal);
      f32 imp = -cp->normal_mass * (vn + bias);
      f32 new_imp = ek_phys_maxf(cp->normal_impulse + imp, 0.0f);
      imp = new_imp - cp->normal_impulse;
      f32 approach = ek_phys_minf(ek_phys_maxf(-cp->normal_mass * vn, 0.0f), ek_phys_maxf(imp, 0.0f));
      if (armed) {
        // Poisson kinetic restitution guarantees no energy gain.
        f32 allowance = restitution * (compression + approach) - cp->restitution_impulse;
        imp = ek_phys_minf(imp, approach + ek_phys_maxf(allowance, 0.0f));
      }
      cp->normal_impulse += imp;
      cp->restitution_impulse += imp - approach;
      cp->total_normal_impulse += imp;

      ek_vec2_t P = { imp * normal.x, imp * normal.y };
      vA = ek_phys2d_mul_sub(vA, mA, P);
      wA -= iA * ek_phys2d_cross(rA, P);
      vB = ek_phys2d_mul_add(vB, mB, P);
      wB += iB * ek_phys2d_cross(rB, P);
    }

    if (sA->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sA->linear_velocity = vA; sA->angular_velocity = wA; }
    if (sB->flags & EK_PHYS2D_BODY_DYNAMIC_FLAG) { sB->linear_velocity = vB; sB->angular_velocity = wB; }
  }
}

static bool ek_phys2d_store_overflow(const ek_phys2d_world_t *w, ek_phys2d_graph_color_t *col, ek_phys_bitset_t *hit_bits) {
  u32 n = col->contact_sims.count;
  ek_phys2d_contact_sim_t *sims = col->contact_sims.data;
  const ek_phys2d_contact_constraint_t *cons = col->overflow_constraints;
  f32 neg_hit_thresh = -w->hit_event_threshold;
  bool any_hit = false;

  for (u32 i = 0u; i < n; i++) {
    ek_phys2d_contact_sim_t *cs = sims + i;
    const ek_phys2d_contact_constraint_t *con = cons + i;
    ek_phys2d_manifold_t *m = &cs->manifold;
    m->rolling_impulse = con->rolling_impulse;
    for (u32 j = 0u; j < m->point_count; j++) {
      m->points[j].normal_impulse = con->points[j].normal_impulse;
      m->points[j].tangent_impulse = con->points[j].tangent_impulse;
      m->points[j].total_normal_impulse = con->points[j].total_normal_impulse;
    }
    if (cs->sim_flags & EK_PHYS2D_SIM_ENABLE_HIT_EVENT) {
      for (u32 j = 0u; j < m->point_count; j++) {
        if (m->points[j].normal_velocity < neg_hit_thresh && m->points[j].total_normal_impulse > 0.0f) {
          ek_phys_bitset_set(hit_bits, (u32)cs->contact_id);
          any_hit = true;
          break;
        }
      }
    }
  }
  return any_hit;
}
