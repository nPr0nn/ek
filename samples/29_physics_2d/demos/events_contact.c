// Events / Contact: a player ball (WASD) collects the debris it touches, which becomes part of it; when collected
// pieces touch the walls, they break off. Begin-touch events and contact data drive it all.

#define CONTACT_DEBRIS_COUNT 20

typedef struct {
  s32 index;
} contact_debris_data_t;

typedef struct {
  ek_phys2d_body_h player;
  ek_phys2d_shape_h core_shape;
  ek_phys2d_body_h debris[CONTACT_DEBRIS_COUNT];
  contact_debris_data_t debris_data[CONTACT_DEBRIS_COUNT];
  f32 force;
  f32 wait;
} contact_event_t;

static void contact_event_create(demo_ctx_t *c) {
  contact_event_t *s = DEMO_STATE(contact_event_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.0f, 0.0f };
  c->camera_zoom = 25.0f * 1.75f;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  static const ek_vec2_t points[] = { { 40.0f, -40.0f }, { -40.0f, -40.0f }, { -40.0f, 40.0f }, { 40.0f, 40.0f } };
  ek_phys2d_chain_create(w, ground, &(ek_phys2d_chain_desc_t){ .points = points, .count = 4u, .is_loop = true });

  s->player = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){
    .type = EK_PHYS_DYNAMIC, .zero_gravity_scale = true, .linear_damping = 0.5f, .angular_damping = 0.5f, .is_bullet = true });
  s->core_shape = ek_phys2d_shape_create_circle(w, s->player, &(ek_phys2d_shape_desc_t){ .enable_contact_events = true },
                                            &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 1.0f });
  for (s32 i = 0; i < CONTACT_DEBRIS_COUNT; ++i) {
    s->debris[i] = EK_PHYS2D_NULL_BODY;
    s->debris_data[i].index = i;
  }
  s->wait = 0.5f;
  s->force = 200.0f;
}

static void contact_event_spawn_debris(demo_ctx_t *c, contact_event_t *s) {
  s32 index = -1;
  for (s32 i = 0; i < CONTACT_DEBRIS_COUNT; ++i) {
    if (s->debris[i].v == 0u) { index = i; break; }
  }
  if (index == -1) return;

  // One random number per statement: Box2D draws them in this order
  ek_phys2d_body_desc_t bd = { .type = EK_PHYS_DYNAMIC, .zero_gravity_scale = true, .user_data = &s->debris_data[index] };
  bd.position.x = demo_random_float_range(c, -38.0f, 38.0f);
  bd.position.y = demo_random_float_range(c, -38.0f, 38.0f);
  bd.rotation = ek_phys2d_rot_make(demo_random_float_range(c, -EK_PI, EK_PI));
  bd.linear_velocity.x = demo_random_float_range(c, -5.0f, 5.0f);
  bd.linear_velocity.y = demo_random_float_range(c, -5.0f, 5.0f);
  bd.angular_velocity = demo_random_float_range(c, -1.0f, 1.0f);
  s->debris[index] = ek_phys2d_body_create(c->world, &bd);

  ek_phys2d_shape_desc_t sd = { .material.restitution = 0.8f };
  if ((index + 1) % 3 == 0) {
    ek_phys2d_shape_create_circle(c->world, s->debris[index], &sd, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f });
  } else if ((index + 1) % 2 == 0) {
    ek_phys2d_shape_create_capsule(c->world, s->debris[index], &sd, &(ek_phys2d_capsule_t){ { 0.0f, -0.25f }, { 0.0f, 0.25f }, 0.25f });
  } else {
    ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.4f, 0.6f);
    ek_phys2d_shape_create_polygon(c->world, s->debris[index], &sd, &box);
  }
}

// Draws the contact between the event's two shapes, looked up through the shape with fewer contacts.
static void contact_event_draw_contact(demo_ctx_t *c, ek_phys2d_shape_h from, ek_phys2d_shape_h other, u32 color) {
  ek_phys2d_world_t *w = c->world;
  ek_phys2d_contact_data_t data[64];
  u32 capacity = ek_phys2d_shape_get_contact_capacity(w, from);
  u32 count = ek_phys2d_shape_get_contact_data(w, from, data, capacity < 64u ? capacity : 64u);
  for (u32 j = 0u; j < count; ++j) {
    if (data[j].shape_a.v != other.v && data[j].shape_b.v != other.v) continue;
    const ek_phys2d_manifold_t *m = &data[j].manifold;
    ek_vec2_t pos_a = ek_phys2d_body_get_world_center(w, ek_phys2d_shape_get_body(w, data[j].shape_a));
    for (u32 k = 0u; k < m->point_count; ++k) {
      ek_vec2_t p1 = ek_vec2_add(pos_a, m->points[k].anchor_a);
      f32 impulse = m->points[k].total_normal_impulse;
      ek_vec2_t p2 = { p1.x + impulse * m->normal.x, p1.y + impulse * m->normal.y };
      demo_draw_segment(c, p1, p2, color);
      demo_draw_point(c, p1, 10.0f, 0xFFFFFFu);
    }
  }
}

static void contact_event_step(demo_ctx_t *c) {
  contact_event_t *s = DEMO_STATE(contact_event_t, c);
  ek_phys2d_world_t *w = c->world;
  demo_text(c, "move using WASD");
  ek_vec2_t position = ek_phys2d_body_get_position(w, s->player);
  if (demo_key_down(c, 'A')) ek_phys2d_body_apply_force(w, s->player, (ek_vec2_t){ -s->force, 0.0f }, position, true);
  if (demo_key_down(c, 'D')) ek_phys2d_body_apply_force(w, s->player, (ek_vec2_t){ s->force, 0.0f }, position, true);
  if (demo_key_down(c, 'W')) ek_phys2d_body_apply_force(w, s->player, (ek_vec2_t){ 0.0f, s->force }, position, true);
  if (demo_key_down(c, 'S')) ek_phys2d_body_apply_force(w, s->player, (ek_vec2_t){ 0.0f, -s->force }, position, true);
  demo_world_step(c);

  s32 debris_to_attach[CONTACT_DEBRIS_COUNT] = { 0 };
  ek_phys2d_shape_h shapes_to_destroy[CONTACT_DEBRIS_COUNT] = { 0 };
  s32 attach_count = 0, destroy_count = 0;

  ek_phys2d_contact_events_t ev = ek_phys2d_world_contact_events(w);
  for (u32 i = 0u; i < ev.begin_count; ++i) {
    const ek_phys2d_contact_begin_event_t *e = &ev.begin_events[i];
    ek_phys2d_body_h body_a = ek_phys2d_shape_get_body(w, e->shape_a);
    ek_phys2d_body_h body_b = ek_phys2d_shape_get_body(w, e->shape_b);
    if (ek_phys2d_shape_get_contact_capacity(w, e->shape_a) < ek_phys2d_shape_get_contact_capacity(w, e->shape_b)) {
      contact_event_draw_contact(c, e->shape_a, e->shape_b, 0x8A2BE2u); // blue violet
    } else {
      contact_event_draw_contact(c, e->shape_b, e->shape_a, 0x9ACD32u); // yellow green
    }

    // The player's side and the other side
    bool player_is_a = body_a.v == s->player.v;
    ek_phys2d_shape_h player_shape = player_is_a ? e->shape_a : e->shape_b;
    ek_phys2d_body_h other_body = player_is_a ? body_b : body_a;
    const contact_debris_data_t *other = ek_phys2d_body_get_user_data(w, other_body);
    if (other == NULL) {
      // A collected piece touched the walls: it breaks off
      if (player_shape.v != s->core_shape.v && destroy_count < CONTACT_DEBRIS_COUNT) {
        bool found = false;
        for (s32 j = 0; j < destroy_count; ++j) {
          if (shapes_to_destroy[j].v == player_shape.v) { found = true; break; }
        }
        if (!found) shapes_to_destroy[destroy_count++] = player_shape;
      }
    } else if (attach_count < CONTACT_DEBRIS_COUNT) {
      debris_to_attach[attach_count++] = other->index;
    }
  }

  for (s32 i = 0; i < attach_count; ++i) {
    s32 index = debris_to_attach[i];
    ek_phys2d_body_h debris = s->debris[index];
    if (!ek_phys2d_body_valid(w, debris)) continue;
    ek_phys2d_transform_t rel = ek_phys2d_xform_inv_mul(ek_phys2d_body_get_transform(w, s->player), ek_phys2d_body_get_transform(w, debris));
    if (ek_phys2d_body_get_shape_count(w, debris) == 0u) continue;
    ek_phys2d_shape_h shape;
    ek_phys2d_body_get_shapes(w, debris, &shape, 1u);
    ek_phys2d_shape_desc_t sd = { .enable_contact_events = true };
    switch (ek_phys2d_shape_get_type(w, shape)) {
      case EK_PHYS2D_SHAPE_CIRCLE: {
        ek_phys2d_circle_t circle = ek_phys2d_shape_get_circle(w, shape);
        circle.center = ek_phys2d_xform_point(rel, circle.center);
        ek_phys2d_shape_create_circle(w, s->player, &sd, &circle);
      } break;
      case EK_PHYS2D_SHAPE_CAPSULE: {
        ek_phys2d_capsule_t capsule = ek_phys2d_shape_get_capsule(w, shape);
        capsule.center1 = ek_phys2d_xform_point(rel, capsule.center1);
        capsule.center2 = ek_phys2d_xform_point(rel, capsule.center2);
        ek_phys2d_shape_create_capsule(w, s->player, &sd, &capsule);
      } break;
      case EK_PHYS2D_SHAPE_POLYGON: {
        ek_phys2d_polygon_t original = ek_phys2d_shape_get_polygon(w, shape);
        ek_phys2d_polygon_t polygon = ek_phys2d_poly_transform(rel, &original);
        ek_phys2d_shape_create_polygon(w, s->player, &sd, &polygon);
      } break;
      default: EK_ASSERT(false); break;
    }
    ek_phys2d_body_destroy(w, debris);
    s->debris[index] = EK_PHYS2D_NULL_BODY;
  }

  for (s32 i = 0; i < destroy_count; ++i) ek_phys2d_shape_destroy(w, shapes_to_destroy[i], false);
  if (destroy_count > 0) ek_phys2d_body_update_mass(w, s->player);

  if (c->hertz > 0.0f && !c->pause) {
    s->wait -= 1.0f / c->hertz;
    if (s->wait < 0.0f) {
      contact_event_spawn_debris(c, s);
      s->wait += 0.5f;
    }
  }
}

static const demo_param_t CONTACT_EVENT_PARAMS[] = {
  DEMO_PARAM_F32(contact_event_t, force, "force", 100.0f, 500.0f),
};

static const demo_def_t DEMO_CONTACT_EVENT = {
  .category = "Events",
  .name = "Contact",
  .help = "WASD: move. The ball collects the debris it touches; collected pieces break off on the walls.",
  .keys = "WASD",
  .state_size = sizeof(contact_event_t),
  .params = DEMO_PARAMS(CONTACT_EVENT_PARAMS),
  .create = contact_event_create,
  .step = contact_event_step,
};
