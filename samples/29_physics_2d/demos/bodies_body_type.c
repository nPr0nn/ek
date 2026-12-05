// Bodies / Body Type: a platform on a prismatic joint between two arms, switched between static, kinematic
// (moving back and forth) and dynamic, with some of its bodies disabled and enabled.
enum { BODY_TYPE_STATIC = 0, BODY_TYPE_KINEMATIC, BODY_TYPE_DYNAMIC };

typedef struct {
  ek_phys2d_body_h attachment, second_attachment, platform, second_payload, touching_body, floating_body;
  s32 type;
  f32 speed;
  bool is_enabled;
} body_type_t;

static void body_type_create(demo_ctx_t *c) {
  body_type_t *s = DEMO_STATE(body_type_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_center = (ek_vec2_t){ 0.8f, 6.4f };
  c->camera_zoom = 25.0f * 0.4f;
  s->type = BODY_TYPE_STATIC;
  s->is_enabled = true;

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .name = "ground" });
  ek_phys2d_shape_create_segment(w, ground, NULL, &(ek_phys2d_segment_t){ { -20.0f, 0.0f }, { 20.0f, 0.0f } });

  ek_phys2d_polygon_t box = ek_phys2d_poly_box(0.5f, 2.0f);
  s->attachment = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -2.0f, 3.0f }, .name = "attach1" });
  ek_phys2d_shape_create_polygon(w, s->attachment, &(ek_phys2d_shape_desc_t){ .density = 1.0f }, &box);

  s->second_attachment = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC, .position = { 3.0f, 3.0f }, .name = "attach2" });
  ek_phys2d_shape_create_polygon(w, s->second_attachment, &(ek_phys2d_shape_desc_t){ .density = 1.0f }, &box);

  {
    s->platform = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC, .position = { -4.0f, 5.0f }, .name = "platform" });
    ek_phys2d_polygon_t plank = ek_phys2d_poly_offset_box(0.5f, 4.0f, (ek_vec2_t){ 4.0f, 0.0f }, ek_phys2d_rot_make(0.5f * EK_PI));
    ek_phys2d_shape_create_polygon(w, s->platform, &(ek_phys2d_shape_desc_t){ .density = 2.0f }, &plank);

    ek_vec2_t pivot = { -2.0f, 5.0f };
    ek_phys2d_revolute_joint_desc_t rd = {
      .base = { .body_a = s->attachment, .body_b = s->platform,
                .local_frame_a.p = ek_phys2d_body_local_point(w, s->attachment, pivot),
                .local_frame_b.p = ek_phys2d_body_local_point(w, s->platform, pivot) },
      .max_motor_torque = 50.0f,
      .enable_motor = true,
    };
    ek_phys2d_joint_create_revolute(w, &rd);

    pivot = (ek_vec2_t){ 3.0f, 5.0f };
    rd.base.body_a = s->second_attachment;
    rd.base.local_frame_a.p = ek_phys2d_body_local_point(w, s->second_attachment, pivot);
    rd.base.local_frame_b.p = ek_phys2d_body_local_point(w, s->platform, pivot);
    ek_phys2d_joint_create_revolute(w, &rd);

    ek_vec2_t anchor = { 0.0f, 5.0f };
    ek_phys2d_prismatic_joint_desc_t pd = {
      .base = { .body_a = ground, .body_b = s->platform,
                .local_frame_a.p = ek_phys2d_body_local_point(w, ground, anchor),
                .local_frame_b.p = ek_phys2d_body_local_point(w, s->platform, anchor) },
      .max_motor_force = 1000.0f,
      .motor_speed = 0.0f,
      .enable_motor = true,
      .lower_translation = -10.0f,
      .upper_translation = 10.0f,
      .enable_limit = true,
    };
    ek_phys2d_joint_create_prismatic(w, &pd);
    s->speed = 3.0f;
  }

  ek_phys2d_polygon_t crate = ek_phys2d_poly_box(0.75f, 0.75f);
  ek_phys2d_body_h crate1 = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { -3.0f, 8.0f }, .name = "crate1" });
  ek_phys2d_shape_create_polygon(w, crate1, &(ek_phys2d_shape_desc_t){ .density = 2.0f }, &crate);

  s->second_payload = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC, .position = { 2.0f, 8.0f }, .name = "crate2" });
  ek_phys2d_shape_create_polygon(w, s->second_payload, &(ek_phys2d_shape_desc_t){ .density = 2.0f }, &crate);

  s->touching_body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC, .position = { 8.0f, 0.2f }, .name = "debris" });
  ek_phys2d_shape_create_capsule(w, s->touching_body, &(ek_phys2d_shape_desc_t){ .density = 2.0f }, &(ek_phys2d_capsule_t){ { 0.0f, 0.0f }, { 1.0f, 0.0f }, 0.25f });

  // A static body touching the debris: a kinematic or dynamic debris creates a contact with it
  ek_phys2d_body_h debris = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC, .position = { 8.5f, 0.2f }, .name = "debris" });
  ek_phys2d_shape_create_capsule(w, debris, NULL, &(ek_phys2d_capsule_t){ { 0.0f, 0.0f }, { 1.0f, 0.0f }, 0.5f });

  s->floating_body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_STATIC, .position = { -8.0f, 12.0f },
                                                               .zero_gravity_scale = true, .name = "floater" });
  ek_phys2d_shape_create_circle(w, s->floating_body, &(ek_phys2d_shape_desc_t){ .density = 2.0f }, &(ek_phys2d_circle_t){ { 0.0f, 0.5f }, 0.25f });
}

static void body_type_set_all(demo_ctx_t *c, ek_phys_body_type_t type) {
  body_type_t *s = DEMO_STATE(body_type_t, c);
  ek_phys2d_world_t *w = c->world;
  ek_phys2d_body_set_type(w, s->platform, type);
  if (type == EK_PHYS_KINEMATIC) {
    ek_phys2d_body_set_linear_velocity(w, s->platform, (ek_vec2_t){ -s->speed, 0.0f });
    ek_phys2d_body_set_angular_velocity(w, s->platform, 0.0f);
  }
  ek_phys2d_body_set_type(w, s->second_attachment, type);
  if (type == EK_PHYS_KINEMATIC) {
    ek_phys2d_body_set_linear_velocity(w, s->second_attachment, (ek_vec2_t){ 0.0f, 0.0f });
    ek_phys2d_body_set_angular_velocity(w, s->second_attachment, 0.0f);
  }
  ek_phys2d_body_set_type(w, s->second_payload, type);
  ek_phys2d_body_set_type(w, s->touching_body, type);
  ek_phys2d_body_set_type(w, s->floating_body, type);
}

static void body_type_changed(demo_ctx_t *c, u32 param) {
  body_type_t *s = DEMO_STATE(body_type_t, c);
  ek_phys2d_world_t *w = c->world;
  if (param == 0u) {
    static const ek_phys_body_type_t types[] = { EK_PHYS_STATIC, EK_PHYS_KINEMATIC, EK_PHYS_DYNAMIC };
    body_type_set_all(c, types[s->type]);
  } else {
    ek_phys2d_body_enable(w, s->attachment, s->is_enabled);
    ek_phys2d_body_enable(w, s->second_payload, s->is_enabled);
    ek_phys2d_body_enable(w, s->floating_body, s->is_enabled);
  }
}

static void body_type_step(demo_ctx_t *c) {
  body_type_t *s = DEMO_STATE(body_type_t, c);
  ek_phys2d_world_t *w = c->world;
  // The kinematic platform turns around at the ends
  if (s->type == BODY_TYPE_KINEMATIC) {
    ek_vec2_t p = ek_phys2d_body_get_position(w, s->platform);
    ek_vec2_t v = ek_phys2d_body_get_linear_velocity(w, s->platform);
    if ((p.x < -14.0f && v.x < 0.0f) || (p.x > 6.0f && v.x > 0.0f)) {
      v.x = -v.x;
      ek_phys2d_body_set_linear_velocity(w, s->platform, v);
    }
  }
  demo_world_step(c);
}

static const c8 *const BODY_TYPE_NAMES[] = { "Static", "Kinematic", "Dynamic" };
static const demo_param_t BODY_TYPE_PARAMS[] = {
  DEMO_PARAM_CHOICE(body_type_t, type, "Type", BODY_TYPE_NAMES),
  DEMO_PARAM_BOOL(body_type_t, is_enabled, "Enable"),
};

static const demo_def_t DEMO_BODY_TYPE = {
  .category = "Bodies",
  .name = "Body Type",
  .help = "Switch the platform and its payload between static, kinematic and dynamic, or disable them.",
  .state_size = sizeof(body_type_t),
  .create = body_type_create,
  .step = body_type_step,
  .changed = body_type_changed,
  .params = DEMO_PARAMS(BODY_TYPE_PARAMS),
};
