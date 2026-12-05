// Shapes / Modify Geometry: one shape changed in place between a circle, capsule, segment and polygon, scaled,
// and its body switched between static, kinematic and dynamic.
enum { MODIFY_CIRCLE = 0, MODIFY_CAPSULE, MODIFY_SEGMENT, MODIFY_POLYGON };

typedef struct {
  ek_phys2d_shape_h shape;
  s32 shape_type;
  f32 scale;
  s32 body_type;
} modify_geometry_t;

static void modify_geometry_create(demo_ctx_t *c) {
  modify_geometry_t *s = DEMO_STATE(modify_geometry_t, c);
  ek_phys2d_world_t *w = c->world;
  c->camera_zoom = 25.0f * 0.25f;
  c->camera_center = (ek_vec2_t){ 0.0f, 5.0f };

  ek_phys2d_body_h ground = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ 0 });
  ek_phys2d_polygon_t floor_box = ek_phys2d_poly_offset_box(10.0f, 1.0f, (ek_vec2_t){ 0.0f, -1.0f }, EK_PHYS2D_ROT_IDENTITY);
  ek_phys2d_shape_create_polygon(w, ground, NULL, &floor_box);

  ek_phys2d_body_h box_body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0.0f, 4.0f } });
  ek_phys2d_polygon_t box = ek_phys2d_poly_box(1.0f, 1.0f);
  ek_phys2d_shape_create_polygon(w, box_body, NULL, &box);

  s->shape_type = MODIFY_CIRCLE;
  s->scale = 1.0f;
  ek_phys2d_body_h body = ek_phys2d_body_create(w, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_KINEMATIC, .position = { 0.0f, 1.0f } });
  s->shape = ek_phys2d_shape_create_circle(w, body, NULL, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f });
  s->body_type = 1;
}

static void modify_geometry_update(demo_ctx_t *c) {
  modify_geometry_t *s = DEMO_STATE(modify_geometry_t, c);
  ek_phys2d_world_t *w = c->world;
  f32 k = s->scale;
  switch (s->shape_type) {
  case MODIFY_CIRCLE: ek_phys2d_shape_set_circle(w, s->shape, &(ek_phys2d_circle_t){ { 0.0f, 0.0f }, 0.5f * k }); break;
  case MODIFY_CAPSULE: ek_phys2d_shape_set_capsule(w, s->shape, &(ek_phys2d_capsule_t){ { -0.5f * k, 0.0f }, { 0.0f, 0.5f * k }, 0.5f * k }); break;
  case MODIFY_SEGMENT: ek_phys2d_shape_set_segment(w, s->shape, &(ek_phys2d_segment_t){ { -0.5f * k, 0.0f }, { 0.75f * k, 0.0f } }); break;
  default: {
    ek_phys2d_polygon_t poly = ek_phys2d_poly_box(0.5f * k, 0.75f * k);
    ek_phys2d_shape_set_polygon(w, s->shape, &poly);
  } break;
  }
  ek_phys2d_body_update_mass(w, ek_phys2d_shape_get_body(w, s->shape));
}

static void modify_geometry_changed(demo_ctx_t *c, u32 param) {
  modify_geometry_t *s = DEMO_STATE(modify_geometry_t, c);
  if (param < 2u) {
    modify_geometry_update(c);
  } else {
    static const ek_phys_body_type_t types[] = { EK_PHYS_STATIC, EK_PHYS_KINEMATIC, EK_PHYS_DYNAMIC };
    ek_phys2d_body_set_type(c->world, ek_phys2d_shape_get_body(c->world, s->shape), types[s->body_type]);
  }
}

static void modify_geometry_step(demo_ctx_t *c) {
  modify_geometry_t *s = DEMO_STATE(modify_geometry_t, c);
  demo_world_step(c);
  ek_phys_body_type_t type = ek_phys2d_body_get_type(c->world, ek_phys2d_shape_get_body(c->world, s->shape));
  s->body_type = type == EK_PHYS_STATIC ? 0 : type == EK_PHYS_KINEMATIC ? 1 : 2;
}

static const c8 *const MODIFY_SHAPES[] = { "Circle", "Capsule", "Segment", "Polygon" };
static const c8 *const MODIFY_TYPES[] = { "Static", "Kinematic", "Dynamic" };
static const demo_param_t MODIFY_GEOMETRY_PARAMS[] = {
  DEMO_PARAM_CHOICE(modify_geometry_t, shape_type, "Shape", MODIFY_SHAPES),
  DEMO_PARAM_F32(modify_geometry_t, scale, "Scale", 0.1f, 10.0f),
  DEMO_PARAM_CHOICE(modify_geometry_t, body_type, "Body type", MODIFY_TYPES),
};

static const demo_def_t DEMO_MODIFY_GEOMETRY = {
  .category = "Shapes",
  .name = "Modify Geometry",
  .help = "Change the shape's geometry and its body's type while it runs.",
  .state_size = sizeof(modify_geometry_t),
  .create = modify_geometry_create,
  .step = modify_geometry_step,
  .changed = modify_geometry_changed,
  .params = DEMO_PARAMS(MODIFY_GEOMETRY_PARAMS),
};
