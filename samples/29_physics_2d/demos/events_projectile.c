// Events / Projectile Event: Ctrl + drag with the left mouse button aims and fires a projectile; where it first
// touches something it explodes (a contact begin event).

typedef struct {
  ek_phys2d_body_h projectile;
  ek_phys2d_shape_h projectile_shape;
  ek_vec2_t point1, point2;
  bool dragging;
} projectile_event_t;

static void projectile_event_create(demo_ctx_t *c) {
  projectile_event_t *s = DEMO_STATE(projectile_event_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ -7.0f, 9.0f };
  c->camera_zoom = 14.0f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .position = { 0.0f, 0.0f } });
  ek_phys2d_shape_desc_t sd = { .enable_sensor_events = true };
  ek_phys2d_shape_create_segment(w, ground, &sd, &(ek_phys2d_segment_t){ { 10.0f, 0.0f }, { 10.0f, 20.0f } });
  ek_phys2d_shape_create_segment(w, ground, &sd, &(ek_phys2d_segment_t){ { -30.0f, 0.0f }, { 30.0f, 0.0f } });

  s->projectile = EK_PHYS2D_NULL_BODY;
  s->projectile_shape = EK_PHYS2D_NULL_SHAPE;
  s->dragging = false;
  s->point1 = s->point2 = (ek_vec2_t){ 0.0f, 0.0f };

  ek_phys2d_polygon_t box = ek_phys2d_poly_rounded_box(0.45f, 0.45f, 0.05f);
  f32 offset = 0.01f, x = 8.0f;
  for (s32 i = 0; i < 8; ++i) {
    f32 shift = i % 2 == 0 ? -offset : offset;
    ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { x + shift, 0.5f + 1.0f * (f32)i } });
    ek_phys2d_shape_create_polygon(w, body, &sd, &box);
  }
}

static void projectile_event_fire(demo_ctx_t *c, projectile_event_t *s) {
  if (s->projectile.v != 0u) ek_phys2d_body_destroy(c->world, s->projectile);
  ek_vec2_t d = ek_vec2_sub(s->point2, s->point1);
  s->projectile = ek_phys2d_body_create(c->world, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .position = s->point1, .linear_velocity = { 4.0f * d.x, 4.0f * d.y }, .is_bullet = true });
  s->projectile_shape = ek_phys2d_shape_create_circle(c->world, s->projectile, &(ek_phys2d_shape_desc_t){ .enable_contact_events = true },
                                                  &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.25f });
}

// The left button is this demo's (no drag joint); Ctrl starts aiming.
static bool projectile_event_mouse_down(demo_ctx_t *c, ek_vec2_t p, s32 button, s32 mods) {
  projectile_event_t *s = DEMO_STATE(projectile_event_t, c);
  if (button != DEMO_MOUSE_LEFT) return false;
  if (mods == DEMO_MOD_CONTROL) {
    s->dragging = true;
    s->point1 = p;
  }
  return true;
}

static bool projectile_event_mouse_up(demo_ctx_t *c, ek_vec2_t p, s32 button) {
  (void)p;
  projectile_event_t *s = DEMO_STATE(projectile_event_t, c);
  if (button != DEMO_MOUSE_LEFT) return false;
  if (s->dragging) {
    s->dragging = false;
    projectile_event_fire(c, s);
  }
  return true;
}

static void projectile_event_mouse_move(demo_ctx_t *c, ek_vec2_t p) {
  projectile_event_t *s = DEMO_STATE(projectile_event_t, c);
  if (s->dragging) s->point2 = p;
}

static void projectile_event_step(demo_ctx_t *c) {
  projectile_event_t *s = DEMO_STATE(projectile_event_t, c);
  ek_phys2d_world_t *w = c->world;
  demo_text(c, "Use Ctrl + Left Mouse to drag and shoot a projectile");
  demo_world_step(c);
  if (s->dragging) {
    demo_draw_segment(c, s->point1, s->point2, 0xFFFFFFu);
    demo_draw_point(c, s->point1, 5.0f, 0x008000u);
    demo_draw_point(c, s->point2, 5.0f, 0xFF0000u);
  }

  ek_phys2d_contact_events_t ev = ek_phys2d_world_contact_events(w);
  for (u32 i = 0u; i < ev.begin_count; ++i) {
    const ek_phys2d_contact_begin_event_t *e = &ev.begin_events[i];
    if (e->shape_a.v != s->projectile_shape.v && e->shape_b.v != s->projectile_shape.v) continue;
    if (ek_phys2d_contact_valid(w, e->contact)) {
      ek_phys2d_contact_data_t data = ek_phys2d_contact_get_data(w, e->contact);
      if (data.manifold.point_count > 0u) {
        ek_vec2_t center = ek_phys2d_body_get_world_center(w, ek_phys2d_shape_get_body(w, data.shape_a));
        ek_phys2d_world_explode(w, &(ek_phys2d_explosion_t){
          .position = ek_vec2_add(center, data.manifold.points[0].anchor_a), .radius = 1.0f, .impulse_per_length = 20.0f });
        ek_phys2d_body_destroy(w, s->projectile);
        s->projectile = EK_PHYS2D_NULL_BODY;
      }
    }
    break;
  }
}

static const demo_def_t DEMO_PROJECTILE_EVENT = {
  .category = "Events",
  .name = "Projectile Event",
  .help = "Ctrl + left drag: aim and fire. The projectile explodes where it first touches.",
  .state_size = sizeof(projectile_event_t),
  .create = projectile_event_create,
  .step = projectile_event_step,
  .mouse_down = projectile_event_mouse_down,
  .mouse_up = projectile_event_mouse_up,
  .mouse_move = projectile_event_mouse_move,
};
