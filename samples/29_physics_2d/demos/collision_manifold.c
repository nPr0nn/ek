// Collision / Manifold: every pair of shape kinds collided on its own (no world), with the contact points and
// normal they give. Drag to move the second shape of every pair; with shift, turn it. Chain segments keep a
// simplex cache between steps (the "enable caching" box).

typedef struct {
  ek_phys2d_simplex_cache_t rox_cache1, rox_cache2, capsule_cache1, capsule_cache2;
  ek_phys2d_hull_t wedge;
  ek_phys2d_transform_t transform;
  f32 angle;
  f32 round;
  ek_vec2_t base_position, start_point;
  f32 base_angle;
  bool dragging, rotating;
  bool show_count, show_ids, show_separation, show_anchors, enable_caching;
} manifold_t;

#define MANIFOLD_SPECULATIVE (4.0f * DEMO_LINEAR_SLOP)

static void manifold_create(demo_ctx_t *c) {
  manifold_t *s = DEMO_STATE(manifold_t, c);
  c->camera_center = (ek_vec2_t){ 1.8f, 0.0f };
  c->camera_zoom = 25.0f * 0.45f;
  s->rox_cache1 = s->rox_cache2 = s->capsule_cache1 = s->capsule_cache2 = (ek_phys2d_simplex_cache_t){ 0 };
  s->transform = EK_PHYS2D_TRANSFORM_IDENTITY;
  s->transform.p = (ek_vec2_t){ 0.17f, 1.12f };
  s->angle = 0.0f;
  s->round = 0.1f;
  s->start_point = s->base_position = (ek_vec2_t){ 0.0f, 0.0f };
  s->base_angle = 0.0f;
  s->dragging = s->rotating = false;
  s->show_count = s->show_ids = s->show_separation = s->show_anchors = false;
  s->enable_caching = true;
  ek_vec2_t points[3] = { { -0.1f, -0.5f }, { 0.1f, -0.5f }, { 0.0f, 0.5f } };
  s->wedge = ek_phys2d_hull_compute(points, 3u, DEMO_LINEAR_SLOP);
}

static void manifold_changed(demo_ctx_t *c, u32 param) {
  manifold_t *s = DEMO_STATE(manifold_t, c);
  if (param == 2u) s->transform.q = ek_phys2d_rot_make(s->angle);
  if (param == 9u) { // Reset
    s->transform = EK_PHYS2D_TRANSFORM_IDENTITY;
    s->angle = 0.0f;
  }
}

static bool manifold_mouse_down(demo_ctx_t *c, ek_vec2_t p, s32 button, s32 mods) {
  manifold_t *s = DEMO_STATE(manifold_t, c);
  if (button != DEMO_MOUSE_LEFT) return false;
  if (mods == 0 && !s->rotating) {
    s->dragging = true;
    s->start_point = p;
    s->base_position = s->transform.p;
    return true;
  }
  if (mods == DEMO_MOD_SHIFT && !s->dragging) {
    s->rotating = true;
    s->start_point = p;
    s->base_angle = s->angle;
    return true;
  }
  return false;
}

static bool manifold_mouse_up(demo_ctx_t *c, ek_vec2_t p, s32 button) {
  (void)p;
  manifold_t *s = DEMO_STATE(manifold_t, c);
  if (button == DEMO_MOUSE_LEFT) s->dragging = s->rotating = false;
  return true;
}

static void manifold_mouse_move(demo_ctx_t *c, ek_vec2_t p) {
  manifold_t *s = DEMO_STATE(manifold_t, c);
  ek_vec2_t d = ek_vec2_sub(p, s->start_point);
  if (s->dragging) {
    s->transform.p.x = s->base_position.x + 0.5f * d.x;
    s->transform.p.y = s->base_position.y + 0.5f * d.y;
  } else if (s->rotating) {
    s->angle = ek_clampf(s->base_angle + 1.0f * d.x, -EK_PI, EK_PI);
    s->transform.q = ek_phys2d_rot_make(s->angle);
  } else {
    demo_mouse_move_default(c, p);
  }
}

// A feature id as C's "%04x"
static sp_str_t manifold_hex(demo_ctx_t *c, u16 id) {
  c8 *out = demo_number_buffer(c);
  const c8 *digits = "0123456789abcdef";
  for (u32 i = 0u; i < 4u; ++i) out[i] = digits[(id >> (12u - 4u * i)) & 15u];
  return (sp_str_t){ out, 4u };
}

static void manifold_draw(demo_ctx_t *c, const manifold_t *s, const ek_phys2d_manifold_t *m, ek_phys2d_transform_t xf_a, ek_phys2d_transform_t xf_b) {
  if (s->show_count) demo_draw_string(c, ek_phys2d_lerp(xf_a.p, xf_b.p, 0.5f), DEMO_COLOR_WHITE, "{}", sp_fmt_uint(m->point_count));
  for (u32 i = 0u; i < m->point_count; ++i) {
    const ek_phys2d_manifold_point_t *mp = &m->points[i];
    ek_vec2_t p1 = mp->point;
    demo_draw_segment(c, p1, ek_phys2d_mul_add(p1, 0.5f, m->normal), DEMO_COLOR_VIOLET);
    if (s->show_anchors) demo_draw_point(c, p1, 5.0f, DEMO_COLOR_RED);
    else demo_draw_point(c, p1, 10.0f, DEMO_COLOR_BLUE);
    if (s->show_ids) demo_draw_string(c, ek_vec2_add(p1, (ek_vec2_t){ 0.05f, -0.02f }), DEMO_COLOR_WHITE, "0x{}", sp_fmt_str(manifold_hex(c, mp->id)));
    if (s->show_separation) {
      demo_draw_string(c, ek_vec2_add(p1, (ek_vec2_t){ 0.05f, 0.03f }), DEMO_COLOR_WHITE, "{}", sp_fmt_str(demo_f(c, mp->separation, 3)));
    }
  }
}

static inline void manifold_solid_circle(demo_ctx_t *c, ek_phys2d_transform_t xf, const ek_phys2d_circle_t *circle, u32 color) {
  demo_draw_solid_circle(c, (ek_phys2d_transform_t){ ek_phys2d_xform_point(xf, circle->center), xf.q }, circle->radius, color);
}

static inline void manifold_capsule(demo_ctx_t *c, ek_phys2d_transform_t xf, const ek_phys2d_capsule_t *capsule, u32 color) {
  demo_draw_capsule(c, ek_phys2d_xform_point(xf, capsule->center1), ek_phys2d_xform_point(xf, capsule->center2), capsule->radius, color);
}

static inline void manifold_segment(demo_ctx_t *c, ek_phys2d_transform_t xf, const ek_phys2d_segment_t *segment, u32 color) {
  demo_draw_segment(c, ek_phys2d_xform_point(xf, segment->point1), ek_phys2d_xform_point(xf, segment->point2), color);
}

static inline void manifold_polygon(demo_ctx_t *c, ek_phys2d_transform_t xf, const ek_phys2d_polygon_t *poly, f32 radius, u32 color) {
  demo_draw_solid_polygon(c, xf, poly->vertices, poly->count, radius, color);
}

// The two chain segments of the rounded polygon and capsule pairs: the first's ghost after it, the second's before
static void manifold_chain_pair(demo_ctx_t *c, ek_phys2d_transform_t xf, const ek_phys2d_chain_segment_t *s1, const ek_phys2d_chain_segment_t *s2, u32 color) {
  ek_vec2_t g2 = ek_phys2d_xform_point(xf, s1->ghost2);
  ek_vec2_t p1 = ek_phys2d_xform_point(xf, s1->segment.point1);
  ek_vec2_t p2 = ek_phys2d_xform_point(xf, s1->segment.point2);
  demo_draw_segment(c, p1, p2, color);
  demo_draw_point(c, p1, 4.0f, color);
  demo_draw_point(c, p2, 4.0f, color);
  demo_draw_segment(c, p2, g2, DEMO_COLOR_LIGHT_GRAY);

  ek_vec2_t g1 = ek_phys2d_xform_point(xf, s2->ghost1);
  p1 = ek_phys2d_xform_point(xf, s2->segment.point1);
  p2 = ek_phys2d_xform_point(xf, s2->segment.point2);
  demo_draw_segment(c, g1, p1, DEMO_COLOR_LIGHT_GRAY);
  demo_draw_segment(c, p1, p2, color);
  demo_draw_point(c, p1, 4.0f, color);
  demo_draw_point(c, p2, 4.0f, color);
}

static void manifold_step(demo_ctx_t *c) {
  manifold_t *s = DEMO_STATE(manifold_t, c);
  ek_vec2_t offset = { -10.0f, -5.0f };
  const ek_vec2_t increment = { 4.0f, 0.0f };
  const u32 color1 = DEMO_COLOR_AQUAMARINE, color2 = DEMO_COLOR_PALE_GOLDEN_ROD;
  const f32 spec = MANIFOLD_SPECULATIVE, slop = DEMO_LINEAR_SLOP;
  ek_phys2d_transform_t xf1, xf2;
  ek_phys2d_manifold_t m;

  if (!s->enable_caching) s->rox_cache1 = s->rox_cache2 = s->capsule_cache1 = s->capsule_cache2 = (ek_phys2d_simplex_cache_t){ 0 };

#define MANIFOLD_PLACE()                                                                                                       \
  do {                                                                                                                         \
    xf1 = (ek_phys2d_transform_t){ offset, EK_PHYS2D_ROT_IDENTITY };                                                           \
    xf2 = (ek_phys2d_transform_t){ ek_vec2_add(s->transform.p, offset), s->transform.q };                                       \
  } while (0)

  { // circle-circle
    ek_phys2d_circle_t circle1 = { { 0.0f, 0.0f }, 0.5f }, circle2 = { { 0.0f, 0.0f }, 1.0f };
    MANIFOLD_PLACE();
    m = ek_phys2d_collide_circles(&circle1, xf1, &circle2, xf2, spec);
    manifold_solid_circle(c, xf1, &circle1, color1);
    manifold_solid_circle(c, xf2, &circle2, color2);
    manifold_draw(c, s, &m, xf1, xf2);
    offset = ek_vec2_add(offset, increment);
  }
  { // capsule-circle
    ek_phys2d_capsule_t capsule = { { -0.5f, 0.0f }, { 0.5f, 0.0f }, 0.25f };
    ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.5f };
    MANIFOLD_PLACE();
    m = ek_phys2d_collide_capsule_circle(&capsule, xf1, &circle, xf2, spec);
    manifold_capsule(c, xf1, &capsule, color1);
    manifold_solid_circle(c, xf2, &circle, color2);
    manifold_draw(c, s, &m, xf1, xf2);
    offset = ek_vec2_add(offset, increment);
  }
  { // segment-circle
    ek_phys2d_segment_t segment = { { -1.0f, 0.0f }, { 1.0f, 0.0f } };
    ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.5f };
    MANIFOLD_PLACE();
    m = ek_phys2d_collide_segment_circle(&segment, xf1, &circle, xf2, spec);
    manifold_segment(c, xf1, &segment, color1);
    manifold_solid_circle(c, xf2, &circle, color2);
    manifold_draw(c, s, &m, xf1, xf2);
    offset = ek_vec2_add(offset, increment);
  }
  { // box-circle
    ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.5f };
    ek_phys2d_polygon_t box = ek_phys2d_poly_square(0.5f);
    box.radius = s->round;
    MANIFOLD_PLACE();
    m = ek_phys2d_collide_poly_circle(&box, xf1, &circle, xf2, spec);
    manifold_polygon(c, xf1, &box, s->round, color1);
    manifold_solid_circle(c, xf2, &circle, color2);
    manifold_draw(c, s, &m, xf1, xf2);
    offset = ek_vec2_add(offset, increment);
  }
  { // capsule-capsule
    ek_phys2d_capsule_t capsule1 = { { -0.5f, 0.0f }, { 0.5f, 0.0f }, 0.25f };
    ek_phys2d_capsule_t capsule2 = { { 0.25f, 0.0f }, { 1.0f, 0.0f }, 0.1f };
    MANIFOLD_PLACE();
    m = ek_phys2d_collide_capsules(&capsule1, xf1, &capsule2, xf2, spec, slop);
    manifold_capsule(c, xf1, &capsule1, color1);
    manifold_capsule(c, xf2, &capsule2, color2);
    manifold_draw(c, s, &m, xf1, xf2);
    offset = ek_vec2_add(offset, increment);
  }
  { // box-capsule
    ek_phys2d_capsule_t capsule = { { -0.4f, 0.0f }, { -0.1f, 0.0f }, 0.1f };
    ek_phys2d_polygon_t box = ek_phys2d_poly_offset_box(0.25f, 1.0f, (ek_vec2_t){ 1.0f, -1.0f }, ek_phys2d_rot_make(0.25f * EK_PI));
    MANIFOLD_PLACE();
    m = ek_phys2d_collide_poly_capsule(&box, xf1, &capsule, xf2, spec, slop);
    manifold_polygon(c, xf1, &box, box.radius, color1);
    manifold_capsule(c, xf2, &capsule, color2);
    manifold_draw(c, s, &m, xf1, xf2);
    offset = ek_vec2_add(offset, increment);
  }
  { // segment-capsule
    ek_phys2d_segment_t segment = { { -1.0f, 0.0f }, { 1.0f, 0.0f } };
    ek_phys2d_capsule_t capsule = { { -0.5f, 0.0f }, { 0.5f, 0.0f }, 0.25f };
    MANIFOLD_PLACE();
    m = ek_phys2d_collide_segment_capsule(&segment, xf1, &capsule, xf2, spec, slop);
    manifold_segment(c, xf1, &segment, color1);
    manifold_capsule(c, xf2, &capsule, color2);
    manifold_draw(c, s, &m, xf1, xf2);
  }

  offset = (ek_vec2_t){ -10.0f, 0.0f };
  f32 h = 0.5f - s->round;
  { // square-square
    ek_phys2d_polygon_t box1 = ek_phys2d_poly_square(0.5f), box = ek_phys2d_poly_square(0.5f);
    MANIFOLD_PLACE();
    m = ek_phys2d_collide_polys(&box1, xf1, &box, xf2, spec, slop);
    manifold_polygon(c, xf1, &box1, box1.radius, color1);
    manifold_polygon(c, xf2, &box, box.radius, color2);
    manifold_draw(c, s, &m, xf1, xf2);
    offset = ek_vec2_add(offset, increment);
  }
  { // box-box
    ek_phys2d_polygon_t box1 = ek_phys2d_poly_box(2.0f, 0.1f), box = ek_phys2d_poly_square(0.25f);
    MANIFOLD_PLACE();
    m = ek_phys2d_collide_polys(&box1, xf1, &box, xf2, spec, slop);
    manifold_polygon(c, xf1, &box1, box1.radius, color1);
    manifold_polygon(c, xf2, &box, box.radius, color2);
    manifold_draw(c, s, &m, xf1, xf2);
    offset = ek_vec2_add(offset, increment);
  }
  { // box-rox
    ek_phys2d_polygon_t box = ek_phys2d_poly_square(0.5f), rox = ek_phys2d_poly_rounded_box(h, h, s->round);
    MANIFOLD_PLACE();
    m = ek_phys2d_collide_polys(&box, xf1, &rox, xf2, spec, slop);
    manifold_polygon(c, xf1, &box, box.radius, color1);
    manifold_polygon(c, xf2, &rox, rox.radius, color2);
    manifold_draw(c, s, &m, xf1, xf2);
    offset = ek_vec2_add(offset, increment);
  }
  { // rox-rox
    ek_phys2d_polygon_t rox = ek_phys2d_poly_rounded_box(h, h, s->round);
    MANIFOLD_PLACE();
    m = ek_phys2d_collide_polys(&rox, xf1, &rox, xf2, spec, slop);
    manifold_polygon(c, xf1, &rox, rox.radius, color1);
    manifold_polygon(c, xf2, &rox, rox.radius, color2);
    manifold_draw(c, s, &m, xf1, xf2);
    offset = ek_vec2_add(offset, increment);
  }
  { // segment-rox
    ek_phys2d_segment_t segment = { { -1.0f, 0.0f }, { 1.0f, 0.0f } };
    ek_phys2d_polygon_t rox = ek_phys2d_poly_rounded_box(h, h, s->round);
    MANIFOLD_PLACE();
    m = ek_phys2d_collide_segment_poly(&segment, xf1, &rox, xf2, spec, slop);
    manifold_segment(c, xf1, &segment, color1);
    manifold_polygon(c, xf2, &rox, rox.radius, color2);
    manifold_draw(c, s, &m, xf1, xf2);
    offset = ek_vec2_add(offset, increment);
  }
  { // wox-wox
    ek_phys2d_polygon_t wox = ek_phys2d_poly_from_hull(&s->wedge, s->round);
    MANIFOLD_PLACE();
    m = ek_phys2d_collide_polys(&wox, xf1, &wox, xf2, spec, slop);
    manifold_polygon(c, xf1, &wox, wox.radius, color1);
    manifold_polygon(c, xf1, &wox, 0.0f, color1);
    manifold_polygon(c, xf2, &wox, wox.radius, color2);
    manifold_polygon(c, xf2, &wox, 0.0f, color2);
    manifold_draw(c, s, &m, xf1, xf2);
    offset = ek_vec2_add(offset, increment);
  }
  { // wox-wox: a pair that once failed (the numbers are doubles rounded to floats, as Box2D's)
    ek_vec2_t p1s[3] = { { (f32)0.175740838, (f32)0.224936664 }, { (f32)-0.301293969, (f32)0.194021404 }, { (f32)-0.105151534, (f32)-0.432157338 } };
    ek_vec2_t p2s[3] = { { (f32)-0.427884758, (f32)-0.225028217 }, { (f32)0.0566576123, (f32)-0.128772855 }, { (f32)0.176625848, (f32)0.338923335 } };
    ek_phys2d_hull_t h1 = ek_phys2d_hull_compute(p1s, 3u, DEMO_LINEAR_SLOP);
    ek_phys2d_hull_t h2 = ek_phys2d_hull_compute(p2s, 3u, DEMO_LINEAR_SLOP);
    ek_phys2d_polygon_t w1 = ek_phys2d_poly_from_hull(&h1, (f32)0.158798501);
    ek_phys2d_polygon_t w2 = ek_phys2d_poly_from_hull(&h2, (f32)0.205900759);
    MANIFOLD_PLACE();
    m = ek_phys2d_collide_polys(&w1, xf1, &w2, xf2, spec, slop);
    manifold_polygon(c, xf1, &w1, w1.radius, color1);
    manifold_polygon(c, xf1, &w1, 0.0f, color1);
    manifold_polygon(c, xf2, &w2, w2.radius, color2);
    manifold_polygon(c, xf2, &w2, 0.0f, color2);
    manifold_draw(c, s, &m, xf1, xf2);
  }

  offset = (ek_vec2_t){ -10.0f, 5.0f };
  { // box-triangle
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(1.0f, 1.0f);
    ek_vec2_t points[3] = { { -0.05f, 0.0f }, { 0.05f, 0.0f }, { 0.0f, 0.1f } };
    ek_phys2d_hull_t hull = ek_phys2d_hull_compute(points, 3u, DEMO_LINEAR_SLOP);
    ek_phys2d_polygon_t tri = ek_phys2d_poly_from_hull(&hull, 0.0f);
    MANIFOLD_PLACE();
    m = ek_phys2d_collide_polys(&box, xf1, &tri, xf2, spec, slop);
    manifold_polygon(c, xf1, &box, 0.0f, color1);
    manifold_polygon(c, xf2, &tri, 0.0f, color2);
    manifold_draw(c, s, &m, xf1, xf2);
    offset = ek_vec2_add(offset, increment);
  }
  const ek_phys2d_chain_segment_t segment1 = { { 2.0f, 1.0f }, { { 1.0f, 1.0f }, { -1.0f, 0.0f } }, { -2.0f, 0.0f }, -1 };
  const ek_phys2d_chain_segment_t segment2 = { { 3.0f, 1.0f }, { { 2.0f, 1.0f }, { 1.0f, 1.0f } }, { -1.0f, 0.0f }, -1 };
  { // chain segment vs circle
    ek_phys2d_circle_t circle = { { 0.0f, 0.0f }, 0.5f };
    MANIFOLD_PLACE();
    m = ek_phys2d_collide_chain_circle(&segment1, xf1, &circle, xf2, spec);
    ek_vec2_t g1 = ek_phys2d_xform_point(xf1, segment1.ghost1), g2 = ek_phys2d_xform_point(xf1, segment1.ghost2);
    ek_vec2_t p1 = ek_phys2d_xform_point(xf1, segment1.segment.point1), p2 = ek_phys2d_xform_point(xf1, segment1.segment.point2);
    demo_draw_segment(c, g1, p1, DEMO_COLOR_LIGHT_GRAY);
    demo_draw_segment(c, p1, p2, color1);
    demo_draw_segment(c, p2, g2, DEMO_COLOR_LIGHT_GRAY);
    manifold_solid_circle(c, xf2, &circle, color2);
    manifold_draw(c, s, &m, xf1, xf2);
    offset.x += 2.0f * increment.x;
  }
  { // chain segment vs rounded polygon
    ek_phys2d_polygon_t rox = ek_phys2d_poly_rounded_box(h, h, s->round);
    MANIFOLD_PLACE();
    ek_phys2d_manifold_t m1 = ek_phys2d_collide_chain_poly(&segment1, xf1, &rox, xf2, &s->rox_cache1, spec, slop);
    ek_phys2d_manifold_t m2 = ek_phys2d_collide_chain_poly(&segment2, xf1, &rox, xf2, &s->rox_cache2, spec, slop);
    manifold_chain_pair(c, xf1, &segment1, &segment2, color1);
    manifold_polygon(c, xf2, &rox, rox.radius, color2);
    demo_draw_point(c, ek_phys2d_xform_point(xf2, rox.centroid), 5.0f, DEMO_COLOR_GAINSBORO);
    manifold_draw(c, s, &m1, xf1, xf2);
    manifold_draw(c, s, &m2, xf1, xf2);
    offset.x += 2.0f * increment.x;
  }
  { // chain segment vs capsule
    ek_phys2d_capsule_t capsule = { { -0.5f, 0.0f }, { 0.5f, 0.0f }, 0.25f };
    MANIFOLD_PLACE();
    ek_phys2d_manifold_t m1 = ek_phys2d_collide_chain_capsule(&segment1, xf1, &capsule, xf2, &s->capsule_cache1, spec, slop);
    ek_phys2d_manifold_t m2 = ek_phys2d_collide_chain_capsule(&segment2, xf1, &capsule, xf2, &s->capsule_cache2, spec, slop);
    manifold_chain_pair(c, xf1, &segment1, &segment2, color1);
    ek_vec2_t p1 = ek_phys2d_xform_point(xf2, capsule.center1), p2 = ek_phys2d_xform_point(xf2, capsule.center2);
    demo_draw_capsule(c, p1, p2, capsule.radius, color2);
    demo_draw_point(c, ek_phys2d_lerp(p1, p2, 0.5f), 5.0f, DEMO_COLOR_GAINSBORO);
    manifold_draw(c, s, &m1, xf1, xf2);
    manifold_draw(c, s, &m2, xf1, xf2);
  }
#undef MANIFOLD_PLACE

  demo_text(c, "mouse button 1: drag");
  demo_text(c, "mouse button 1 + shift: rotate");
}

static const demo_param_t MANIFOLD_PARAMS[] = {
  DEMO_PARAM_F32(manifold_t, transform.p.x, "x offset", -2.0f, 2.0f),
  DEMO_PARAM_F32(manifold_t, transform.p.y, "y offset", -2.0f, 2.0f),
  DEMO_PARAM_F32(manifold_t, angle, "angle", -EK_PI, EK_PI),
  DEMO_PARAM_F32(manifold_t, round, "round", 0.0f, 0.4f),
  DEMO_PARAM_BOOL(manifold_t, show_count, "show count"),
  DEMO_PARAM_BOOL(manifold_t, show_ids, "show ids"),
  DEMO_PARAM_BOOL(manifold_t, show_separation, "show separation"),
  DEMO_PARAM_BOOL(manifold_t, show_anchors, "show anchors"),
  DEMO_PARAM_BOOL(manifold_t, enable_caching, "enable caching"),
  DEMO_PARAM_BUTTON("Reset"),
};

static const demo_def_t DEMO_MANIFOLD = {
  .category = "Collision",
  .name = "Manifold",
  .help = "Contact manifolds of every pair of shape kinds. Drag to move the second shapes; shift + drag turns them.",
  .state_size = sizeof(manifold_t),
  .params = DEMO_PARAMS(MANIFOLD_PARAMS),
  .create = manifold_create,
  .step = manifold_step,
  .mouse_down = manifold_mouse_down,
  .mouse_up = manifold_mouse_up,
  .mouse_move = manifold_mouse_move,
  .changed = manifold_changed,
};
