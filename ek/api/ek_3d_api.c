// ek.h's 3D: cameras, scenes, lights, meshes, materials, draws and debug
// drawing over the renderer's 3D (render/ek_render_mesh.c).

struct ek_3d_api {
  // Unit shapes for ek_draw_cube and friends: made on lane 0 at the first 3D call.
  ek_mesh_t cube, sphere, cylinder, cone, plane, triangle, disk, quad;
  ek_material_t two_sided; // the default look, both faces (triangles)
  ek_material_t billboard; // unlit, blended, both faces: the texture in place of its own
  u32 scene_depth;         // the 3D view's place in the view stack (ek_t.view_depth); 0: none
  // The scene's camera (billboards face it): its axes in the world.
  ek_vec3_t cam_right, cam_up, cam_forward;
  // The controllers' drags: whether the press that started one was ours (not the UI's).
  bool orbit_turning, orbit_panning;
  bool fly_looking;
  // Dynamic resolution (ek_quality_t): one scale for the frame's dynamic scenes, updated at the frame's first.
  ek_dynres_t dynres;
  u64 dynres_frame, dynres_ns;
};

static bool ek_3d_ui_has_mouse(ek_t *e) {
  return e->ui && ek_ui_wants_mouse(e->ui);
}

static ek_mesh_t ek_3d_mesh_of(ek_t *e, ek_mesh_data_t data) {
  return (ek_mesh_t){ ek_render_mesh_create(e->render, &data).v };
}

// Lane 0: the API's state, its unit shapes made the first time.
static ek_3d_api_t *ek_3d_api(ek_t *e) {
  if (e->api3d) return e->api3d;
  EK_ASSERT(ek_lane_idx() == 0);
  ek_3d_api_t *a = EK_PUSH(e->arena, ek_3d_api_t);
  e->api3d = a;
  if (!e->render) return a;
  ek_temp_t t = ek_scratch_begin(NULL);
  a->cube = ek_3d_mesh_of(e, ek_mesh_gen_cube(t.arena, 1.0f, 1.0f, 1.0f));
  a->sphere = ek_3d_mesh_of(e, ek_mesh_gen_sphere(t.arena, 1.0f, 24, 48));
  a->cylinder = ek_3d_mesh_of(e, ek_mesh_gen_cylinder(t.arena, 1.0f, 1.0f, 48));
  a->cone = ek_3d_mesh_of(e, ek_mesh_gen_cone(t.arena, 1.0f, 1.0f, 48));
  a->plane = ek_3d_mesh_of(e, ek_mesh_gen_plane(t.arena, 1.0f, 1.0f, 1, 1));
  a->triangle = ek_3d_mesh_of(e, ek_mesh_gen_triangle(t.arena, (ek_vec3_t){ 0, 0, 0 }, (ek_vec3_t){ 1, 0, 0 }, (ek_vec3_t){ 0, 1, 0 }));
  a->disk = ek_3d_mesh_of(e, ek_mesh_gen_disk(t.arena, 1.0f, 48));
  ek_temp_end(t);
  // The billboard quad: in XY facing +Z, uv (0, 0) at the top left like a texture's first row.
  const ek_vec3_t quad_positions[4] = { { -0.5f, -0.5f, 0 }, { 0.5f, -0.5f, 0 }, { 0.5f, 0.5f, 0 }, { -0.5f, 0.5f, 0 } };
  const ek_vec3_t quad_normals[4] = { { 0, 0, 1 }, { 0, 0, 1 }, { 0, 0, 1 }, { 0, 0, 1 } };
  const ek_vec2_t quad_uvs[4] = { { 0, 1 }, { 1, 1 }, { 1, 0 }, { 0, 0 } };
  const u32 quad_indices[6] = { 0, 1, 2, 0, 2, 3 };
  a->quad = ek_3d_mesh_of(e, (ek_mesh_data_t){ .positions = quad_positions, .normals = quad_normals, .uvs = quad_uvs,
                                               .vertex_count = 4, .indices = quad_indices, .index_count = 6 });
  a->two_sided = (ek_material_t){ ek_render_material_create(e->render, &(ek_render_material_t){ .double_sided = true }).v };
  a->billboard = (ek_material_t){ ek_render_material_create(e->render, &(ek_render_material_t){
    .double_sided = true, .unlit = true, .alpha = EK_RENDER_ALPHA_BLEND }).v };
  return a;
}

// ---------------------------------------------------------------------------
// Cameras

static ek_vec3_t ek_3d_forward(const ek_camera3d_t *c) {
  ek_vec3_t f = ek_vec3_sub(c->target, c->position);
  return ek_vec3_length_sq(f) > 0.0f ? ek_vec3_normalize(f) : (ek_vec3_t){ 0, 0, -1 };
}

ek_mat4_t ek_camera3d_view(const ek_camera3d_t *camera) {
  ek_vec3_t f = ek_3d_forward(camera);
  ek_vec3_t up = ek_vec3_length_sq(camera->up) > 0.0f ? ek_vec3_normalize(camera->up) : (ek_vec3_t){ 0, 1, 0 };
  if (ek_vec3_length_sq(ek_vec3_cross(f, up)) < 1e-10f) {
    up = f.y < 0.0f ? (ek_vec3_t){ 0, 0, -1 } : (ek_vec3_t){ 0, 0, 1 }; // straight down or up: north is up
  }
  return ek_mat4_look_at(camera->position, ek_vec3_add(camera->position, f), up);
}

ek_mat4_t ek_camera3d_projection(const ek_camera3d_t *camera, f32 aspect) {
  aspect = aspect > 0.0f ? aspect : 1.0f;
  f32 z_near = camera->z_near > 0.0f ? camera->z_near : 0.1f;
  if (camera->projection == EK_PROJECTION_ORTHOGRAPHIC) {
    f32 h = (camera->fov > 0.0f ? camera->fov : 10.0f) * 0.5f, w = h * aspect;
    f32 z_far = camera->z_far > z_near ? camera->z_far : 1000.0f;
    return ek_mat4_ortho(-w, w, -h, h, z_near, z_far);
  }
  f32 fov = ek_radians(camera->fov > 0.0f ? EK_MIN(camera->fov, 179.0f) : 60.0f);
  if (camera->z_far > z_near) return ek_mat4_perspective(fov, aspect, z_near, camera->z_far);
  return ek_mat4_perspective_infinite(fov, aspect, z_near);
}

static ek_mat4_t ek_3d_view_projection(ek_t *e, const ek_camera3d_t *camera, f32 *w, f32 *h) {
  *w = (f32)EK_MAX(ek_canvas_width(e), 1u);
  *h = (f32)EK_MAX(ek_canvas_height(e), 1u);
  return ek_mat4_mul(ek_camera3d_projection(camera, *w / *h), ek_camera3d_view(camera));
}

ek_ray_t ek_camera3d_ray(ek_t *e, const ek_camera3d_t *camera, ek_vec2_t point) {
  f32 w, h;
  ek_mat4_t vp = ek_3d_view_projection(e, camera, &w, &h);
  return ek_ray_from_ndc(ek_mat4_invert(vp), point.x / w * 2.0f - 1.0f, 1.0f - point.y / h * 2.0f);
}

bool ek_camera3d_to_screen(ek_t *e, const ek_camera3d_t *camera, ek_vec3_t world, ek_vec2_t *out) {
  f32 w, h;
  ek_vec4_t c = ek_mat4_mul_vec4(ek_3d_view_projection(e, camera, &w, &h), (ek_vec4_t){ world.x, world.y, world.z, 1.0f });
  *out = (ek_vec2_t){ 0, 0 };
  if (c.w <= 0.0f) return false;
  *out = (ek_vec2_t){ (c.x / c.w * 0.5f + 0.5f) * w, (0.5f - c.y / c.w * 0.5f) * h };
  return true;
}

// Yaw about +Y (0: looking down -Z) and pitch (up positive) of a direction.
static void ek_3d_angles(ek_vec3_t d, f32 *yaw, f32 *pitch) {
  d = ek_vec3_normalize(d);
  *yaw = ek_atan2f(d.x, -d.z);
  *pitch = ek_asinf(d.y);
}

static ek_vec3_t ek_3d_direction(f32 yaw, f32 pitch) {
  f32 cp = ek_cosf(pitch);
  return (ek_vec3_t){ ek_sinf(yaw) * cp, ek_sinf(pitch), -ek_cosf(yaw) * cp };
}

#define EK_3D_PITCH_LIMIT 1.55334303f // 89 degrees

// Tracks a drag of button: starts on a press the UI doesn't take, ends on release.
static bool ek_3d_drag(ek_t *e, ek_mouse_button_t button, bool *dragging) {
  if (ek_mouse_pressed(e, button)) *dragging = !ek_3d_ui_has_mouse(e);
  if (!ek_mouse_down(e, button)) *dragging = false;
  return *dragging;
}

void ek_camera3d_orbit(ek_t *e, ek_camera3d_t *camera) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_3d_api_t *a = ek_3d_api(e);
  ek_vec3_t offset = ek_vec3_sub(camera->position, camera->target);
  f32 distance = ek_vec3_length(offset);
  if (distance <= 0.0f) {
    offset = (ek_vec3_t){ 0, 0, 5 };
    distance = 5.0f;
  }
  f32 yaw, pitch;
  ek_3d_angles(ek_vec3_negate(offset), &yaw, &pitch); // the way the camera looks
  ek_vec2_t md = ek_mouse_delta(e);
  f32 dt = ek_frame_dt(e);
  if (ek_3d_drag(e, EK_MOUSE_LEFT, &a->orbit_turning)) {
    yaw += md.x * 0.008f;
    pitch -= md.y * 0.008f;
  }
  ek_vec2_t stick = ek_pad_stick(e, EK_PAD_ANY, EK_PAD_STICK_RIGHT);
  yaw += stick.x * 2.5f * dt;
  pitch -= stick.y * 2.5f * dt;
  pitch = ek_clampf(pitch, -EK_3D_PITCH_LIMIT, EK_3D_PITCH_LIMIT);
  bool panning = ek_3d_drag(e, EK_MOUSE_RIGHT, &a->orbit_panning) || (ek_mouse_down(e, EK_MOUSE_MIDDLE) && !ek_3d_ui_has_mouse(e));
  ek_vec3_t look = ek_3d_direction(yaw, pitch);
  if (panning) {
    ek_vec3_t right = ek_vec3_normalize(ek_vec3_cross(look, (ek_vec3_t){ 0, 1, 0 }));
    ek_vec3_t up = ek_vec3_cross(right, look);
    f32 k = distance * 0.0015f;
    camera->target = ek_vec3_add(camera->target, ek_vec3_add(ek_vec3_scale(right, -md.x * k), ek_vec3_scale(up, md.y * k)));
  }
  f32 wheel = ek_3d_ui_has_mouse(e) ? 0.0f : ek_mouse_wheel(e).y;
  if (wheel != 0.0f) distance *= ek_exp2f(-wheel * 0.152f); // a notch: about 10%
  distance = ek_clampf(distance, 0.01f, 1e6f);
  camera->position = ek_vec3_mad(camera->target, look, -distance);
  camera->up = (ek_vec3_t){ 0, 1, 0 };
}

void ek_camera3d_fly(ek_t *e, ek_camera3d_t *camera, f32 speed) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_3d_api_t *a = ek_3d_api(e);
  f32 yaw, pitch;
  ek_3d_angles(ek_3d_forward(camera), &yaw, &pitch);
  f32 dt = ek_frame_dt(e);
  bool was_looking = a->fly_looking;
  if (ek_3d_drag(e, EK_MOUSE_RIGHT, &a->fly_looking) && was_looking) {
    ek_vec2_t md = ek_mouse_delta(e);
    yaw += md.x * 0.0025f;
    pitch -= md.y * 0.0025f;
  }
  if (a->fly_looking != was_looking) ek_mouse_set_relative(e, a->fly_looking);
  ek_vec2_t look = ek_pad_stick(e, EK_PAD_ANY, EK_PAD_STICK_RIGHT);
  yaw += look.x * 2.5f * dt;
  pitch -= look.y * 2.5f * dt;
  pitch = ek_clampf(pitch, -EK_3D_PITCH_LIMIT, EK_3D_PITCH_LIMIT);
  ek_vec3_t forward = ek_3d_direction(yaw, pitch);
  ek_vec3_t right = ek_vec3_normalize(ek_vec3_cross(forward, (ek_vec3_t){ 0, 1, 0 }));
  ek_vec2_t move = ek_pad_stick(e, EK_PAD_ANY, EK_PAD_STICK_LEFT);
  f32 f = -move.y, r = move.x, u = 0.0f;
  if (!e->ui || !ek_ui_wants_keyboard(e->ui)) {
    f += (ek_key_down(e, EK_KEY_W) ? 1.0f : 0.0f) - (ek_key_down(e, EK_KEY_S) ? 1.0f : 0.0f);
    r += (ek_key_down(e, EK_KEY_D) ? 1.0f : 0.0f) - (ek_key_down(e, EK_KEY_A) ? 1.0f : 0.0f);
    u += (ek_key_down(e, EK_KEY_E) ? 1.0f : 0.0f) - (ek_key_down(e, EK_KEY_Q) ? 1.0f : 0.0f);
  }
  f32 v = (speed > 0.0f ? speed : 5.0f) * dt;
  if (ek_key_down(e, EK_KEY_LEFT_SHIFT) || ek_key_down(e, EK_KEY_RIGHT_SHIFT)) v *= 4.0f;
  ek_vec3_t step = ek_vec3_add(ek_vec3_add(ek_vec3_scale(forward, f), ek_vec3_scale(right, r)), (ek_vec3_t){ 0, u, 0 });
  camera->position = ek_vec3_mad(camera->position, step, v);
  camera->target = ek_vec3_add(camera->position, forward);
  camera->up = (ek_vec3_t){ 0, 1, 0 };
}

// ---------------------------------------------------------------------------
// Scenes and lights

// The dynamic resolution's scale this frame: from the GPU's frame time against the frame's budget (the frame target,
// else 60 Hz: not the monitor's refresh, which the web guesses from frame intervals, so a slow page would see a slow
// display and a big budget). Replays hold full size: their pixels must repeat.
static f32 ek_3d_dynamic_scale(ek_t *e, ek_3d_api_t *a) {
  if (e->automation.replaying) return 1.0f;
  if (a->dynres_frame != e->frame_index + 1u) {
    u64 now = ek_platform_time_ns();
    f32 dt = a->dynres_ns ? (f32)((f64)(now - a->dynres_ns) * 1e-9) : 0.0f;
    a->dynres_ns = now;
    a->dynres_frame = e->frame_index + 1u;
    f32 hz = ek_frame_target(e);
    if (hz <= 0.0f) hz = 60.0f;
    ek_dynres_update(&a->dynres, e->gpu ? ek_gpu_frame_time(e->gpu) : 0.0f, 1000.0f / hz, dt, 0.5f, 1.0f);
  }
  return a->dynres.scale > 0.0f ? a->dynres.scale : 1.0f;
}

// From ek_view_begin, after the 2D view is in place (it gives the target).
static void ek_3d_view_begin(ek_t *e, const ek_view_t *view) {
  EK_ASSERT(ek_lane_idx() == 0);
  ek_3d_api_t *a = ek_3d_api(e);
  EK_ASSERT(!a->scene_depth && "3D views don't nest");
  if (a->scene_depth) return;
  a->scene_depth = e->view_depth;
  const ek_scene3d_t none = {0}, *look = view->scene ? view->scene : &none;
  u32 w, h;
  ek_render_view_size(e->render, e->input.window_width, e->input.window_height, &w, &h);
  // Whole pixels inside the target.
  ek_rect_t vp = view->viewport;
  f32 x0 = 0.0f, y0 = 0.0f, x1 = (f32)w, y1 = (f32)h;
  if (vp.width > 0.0f && vp.height > 0.0f) {
    x0 = ek_clampf(ek_floorf(vp.x + 0.5f), 0.0f, (f32)w);
    y0 = ek_clampf(ek_floorf(vp.y + 0.5f), 0.0f, (f32)h);
    x1 = ek_clampf(ek_floorf(vp.x + vp.width + 0.5f), x0, (f32)w);
    y1 = ek_clampf(ek_floorf(vp.y + vp.height + 0.5f), y0, (f32)h);
  }
  f32 aspect = y1 > y0 ? (x1 - x0) / (y1 - y0) : 1.0f;
  ek_mat4_t v = ek_camera3d_view(view->camera3d);
  // The view's rows are the camera's right, up and back.
  a->cam_right = (ek_vec3_t){ v.m[0][0], v.m[1][0], v.m[2][0] };
  a->cam_up = (ek_vec3_t){ v.m[0][1], v.m[1][1], v.m[2][1] };
  a->cam_forward = (ek_vec3_t){ -v.m[0][2], -v.m[1][2], -v.m[2][2] };
  // The quality's values for the fields the game left at zero (ek_quality_t).
  ek_quality_t quality = look->quality;
  if (quality == EK_QUALITY_AUTO) quality = e->gpu && ek_gpu_integrated(e->gpu) ? EK_QUALITY_MEDIUM : EK_QUALITY_HIGH;
  bool high = quality == EK_QUALITY_HIGH, low = quality == EK_QUALITY_LOW;
  f32 scale = look->render_scale > 0.0f ? look->render_scale : high ? 1.0f : ek_3d_dynamic_scale(e, a);
  e->stats_next.scale3d = ek_clampf(scale, 0.25f, 1.0f);
  ek_render_scene_begin(e->render, &(ek_render_scene_desc_t){
    .view = v,
    .projection = ek_camera3d_projection(view->camera3d, aspect),
    .ambient_sky = look->ambient_sky,
    .ambient_ground = look->ambient_ground,
    .exposure = look->exposure,
    .shadow_distance = look->shadow_distance,
    .shadow_size = look->shadow_size ? look->shadow_size : low ? 512u : 1024u,
    .shadow_cascades = look->shadow_cascades ? look->shadow_cascades : high ? 4u : low ? 2u : 3u,
    .shadow_softness = EK_MAX(look->shadow_softness, 0.0f),
    .samples = look->no_msaa || !high ? 1u : 4u,
    .scale = scale,
    .viewport = { x0, y0, x1 - x0, y1 - y0 },
    .environment = { look->environment.v },
    .environment_intensity = look->environment_intensity,
    .sky = look->sky,
    .sky_blur = look->sky_blur,
    .bloom = ek_clampf(look->bloom, 0.0f, 4.0f),
    .bloom_threshold = look->bloom_threshold,
    .vignette = ek_clampf(look->vignette, 0.0f, 1.0f),
    .grade = look->grade,
    .outline = ek_clampf(look->outline, 0.0f, 16.0f),
    .outline_color = look->outline_color,
    .contact_shadows = ek_clampf(look->contact_shadows, 0.0f, 1.0f),
    .contact_length = look->contact_length,
    .occlusion = ek_clampf(look->occlusion, 0.0f, 4.0f),
    .occlusion_radius = look->occlusion_radius,
    .depth = look->depth,
    .fog = EK_MAX(look->fog, 0.0f),
    .fog_height = look->fog_height,
    .fog_base = look->fog_base,
    .fog_color = look->fog_color,
    .fog_sun = look->fog_sun,
    .fog_max = look->fog_max,
  });
}

// From ek_view_end, before the 2D view is.
static void ek_3d_view_end(ek_t *e) {
  ek_3d_api_t *a = e->api3d;
  if (!a || a->scene_depth != e->view_depth) return;
  a->scene_depth = 0;
  ek_render_scene_end(e->render);
}

ek_texture_t ek_scene_depth(ek_t *e) {
  return e->render ? (ek_texture_t){ ek_render_scene_depth(e->render).v } : (ek_texture_t){0};
}

void ek_light_pro(ek_t *e, const ek_light_t *light) {
  if (!e->render) return;
  f32 outer = 0.5f * ek_radians(light->angle > 0.0f ? EK_MIN(light->angle, 179.0f) : 90.0f);
  f32 soft = light->softness > 0.0f ? ek_clampf(light->softness, 0.0f, 1.0f) : 0.2f;
  ek_render_light(e->render, &(ek_render_light_t){
    .kind = (ek_render_light_kind_t)light->kind,
    .position = light->position,
    .direction = light->direction,
    .color = light->color,
    .intensity = light->intensity,
    .range = light->range,
    .outer_angle = outer,
    .inner_angle = EK_MAX(outer * (1.0f - soft), 1e-4f),
    .shadows = light->shadows,
  });
}

void ek_light_directional(ek_t *e, ek_vec3_t direction, ek_color_t color, f32 intensity, bool shadows) {
  ek_light_pro(e, &(ek_light_t){ .kind = EK_LIGHT_DIRECTIONAL, .direction = direction, .color = color,
                                 .intensity = intensity, .shadows = shadows });
}

void ek_light_point(ek_t *e, ek_vec3_t position, ek_color_t color, f32 intensity, f32 range) {
  ek_light_pro(e, &(ek_light_t){ .kind = EK_LIGHT_POINT, .position = position, .color = color, .intensity = intensity,
                                 .range = range });
}

void ek_light_spot(ek_t *e, ek_vec3_t position, ek_vec3_t direction, ek_color_t color, f32 intensity, f32 range, f32 angle) {
  ek_light_pro(e, &(ek_light_t){ .kind = EK_LIGHT_SPOT, .position = position, .direction = direction, .color = color,
                                 .intensity = intensity, .range = range, .angle = angle });
}

// ---------------------------------------------------------------------------
// Meshes and materials

ek_mesh_t ek_mesh_create(ek_t *e, const ek_mesh_data_t *data) {
  if (!e->render) return (ek_mesh_t){0};
  ek_3d_api(e);
  return (ek_mesh_t){ ek_render_mesh_create(e->render, data).v };
}

// A generated shape, made from scratch memory.
#define EK_3D_MESH_GEN(call)                       \
  do {                                             \
    if (!e->render) return (ek_mesh_t){0};          \
    ek_3d_api(e);                                  \
    ek_temp_t t_ = ek_scratch_begin(NULL);          \
    ek_arena_t *arena = t_.arena;                  \
    ek_mesh_t m_ = ek_3d_mesh_of(e, call);         \
    ek_temp_end(t_);                               \
    return m_;                                     \
  } while (0)

ek_mesh_t ek_mesh_cube(ek_t *e, f32 width, f32 height, f32 depth) {
  EK_3D_MESH_GEN(ek_mesh_gen_cube(arena, width, height, depth));
}
ek_mesh_t ek_mesh_plane(ek_t *e, f32 width, f32 depth, u32 x_divisions, u32 z_divisions) {
  EK_3D_MESH_GEN(ek_mesh_gen_plane(arena, width, depth, x_divisions, z_divisions));
}
ek_mesh_t ek_mesh_sphere(ek_t *e, f32 radius, u32 rings, u32 slices) {
  EK_3D_MESH_GEN(ek_mesh_gen_sphere(arena, radius, rings, slices));
}
ek_mesh_t ek_mesh_cylinder(ek_t *e, f32 radius, f32 height, u32 slices) {
  EK_3D_MESH_GEN(ek_mesh_gen_cylinder(arena, radius, height, slices));
}
ek_mesh_t ek_mesh_cone(ek_t *e, f32 radius, f32 height, u32 slices) {
  EK_3D_MESH_GEN(ek_mesh_gen_cone(arena, radius, height, slices));
}
ek_mesh_t ek_mesh_torus(ek_t *e, f32 radius, f32 tube_radius, u32 rings, u32 sides) {
  EK_3D_MESH_GEN(ek_mesh_gen_torus(arena, radius, tube_radius, rings, sides));
}
ek_mesh_t ek_mesh_capsule(ek_t *e, f32 radius, f32 height, u32 rings, u32 slices) {
  EK_3D_MESH_GEN(ek_mesh_gen_capsule(arena, radius, height, rings, slices));
}
ek_mesh_t ek_mesh_disk(ek_t *e, f32 radius, u32 sides) {
  EK_3D_MESH_GEN(ek_mesh_gen_disk(arena, radius, sides));
}
ek_mesh_t ek_mesh_triangle(ek_t *e, ek_vec3_t a, ek_vec3_t b, ek_vec3_t c) {
  EK_3D_MESH_GEN(ek_mesh_gen_triangle(arena, a, b, c));
}

ek_aabb_t ek_mesh_bounds(ek_t *e, ek_mesh_t mesh) {
  return e->render ? ek_render_mesh_bounds(e->render, (ek_render_mesh_h){ mesh.v }) : (ek_aabb_t){0};
}

bool ek_mesh_update(ek_t *e, ek_mesh_t mesh, const ek_mesh_data_t *data) {
  EK_ASSERT(ek_lane_idx() == 0);
  return e->render && ek_render_mesh_update(e->render, (ek_render_mesh_h){ mesh.v }, data);
}

void ek_mesh_unload(ek_t *e, ek_mesh_t mesh) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (e->render) ek_render_mesh_destroy(e->render, (ek_render_mesh_h){ mesh.v });
}

static ek_render_material_t ek_3d_material(const ek_material_config_t *c) {
  return (ek_render_material_t){
    .base_color = c->color,
    .base_texture = (ek_gpu_texture_h){ c->texture.v },
    .metallic = c->metallic,
    .roughness = c->roughness,
    .emissive = c->emissive,
    .emissive_strength = c->emissive_strength,
    .metal_rough_texture = (ek_gpu_texture_h){ c->metal_rough_texture.v },
    .normal_texture = (ek_gpu_texture_h){ c->normal_texture.v },
    .normal_scale = c->normal_scale,
    .occlusion_texture = (ek_gpu_texture_h){ c->occlusion_texture.v },
    .occlusion_strength = c->occlusion_strength,
    .emissive_texture = (ek_gpu_texture_h){ c->emissive_texture.v },
    .alpha = (ek_render_alpha_t)c->alpha,
    .alpha_cutoff = c->alpha_cutoff,
    .transmission = c->transmission,
    .ior = c->ior,
    .thickness = c->thickness,
    .transmission_texture = (ek_gpu_texture_h){ c->transmission_texture.v },
    .double_sided = c->double_sided,
    .unlit = c->unlit,
  };
}

ek_material_t ek_material_create(ek_t *e, const ek_material_config_t *config) {
  if (!e->render) return (ek_material_t){0};
  ek_3d_api(e);
  ek_render_material_t m = ek_3d_material(config);
  return (ek_material_t){ ek_render_material_create(e->render, &m).v };
}

void ek_material_update(ek_t *e, ek_material_t material, const ek_material_config_t *config) {
  if (!e->render) return;
  ek_render_material_t m = ek_3d_material(config);
  ek_render_material_update(e->render, (ek_render_material_h){ material.v }, &m);
}

void ek_material_unload(ek_t *e, ek_material_t material) {
  if (e->render) ek_render_material_destroy(e->render, (ek_render_material_h){ material.v });
}

// ---------------------------------------------------------------------------
// Draws

void ek_draw_mesh_pro(ek_t *e, ek_mesh_t mesh, ek_material_t material, ek_mat4_t transform, ek_color_t tint, u32 flags) {
  if (!e->render) return;
  ek_render_mesh_draw(e->render, (ek_render_mesh_h){ mesh.v }, (ek_render_material_h){ material.v }, &transform, tint, flags);
}

void ek_draw_mesh(ek_t *e, ek_mesh_t mesh, ek_material_t material, ek_mat4_t transform) {
  ek_draw_mesh_pro(e, mesh, material, transform, EK_BLANK, 0);
}

// The shapes need the unit meshes: there are none before the first 3D view
// (made on lane 0 at its begin), and then draws outside one drop anyway.
static const ek_3d_api_t *ek_3d_shapes(ek_t *e) {
  return e->render ? e->api3d : NULL;
}

void ek_draw_cube(ek_t *e, ek_vec3_t center, ek_vec3_t size, ek_color_t color) {
  const ek_3d_api_t *a = ek_3d_shapes(e);
  if (!a) return;
  ek_draw_mesh_pro(e, a->cube, (ek_material_t){0}, ek_mat4_mul(ek_mat4_translate(center), ek_mat4_scale(size)), color, 0);
}

void ek_draw_sphere(ek_t *e, ek_vec3_t center, f32 radius, ek_color_t color) {
  const ek_3d_api_t *a = ek_3d_shapes(e);
  if (!a) return;
  ek_mat4_t m = ek_mat4_mul(ek_mat4_translate(center), ek_mat4_scale((ek_vec3_t){ radius, radius, radius }));
  ek_draw_mesh_pro(e, a->sphere, (ek_material_t){0}, m, color, 0);
}

// A unit shape along +Y (from -0.5 to 0.5), stretched from a to b with radius across.
static bool ek_3d_between(ek_vec3_t a, ek_vec3_t b, f32 radius, ek_mat4_t *out) {
  ek_vec3_t axis = ek_vec3_sub(b, a);
  f32 len = ek_vec3_length(axis);
  if (len <= 0.0f) return false;
  ek_quat_t q = ek_quat_from_to((ek_vec3_t){ 0, 1, 0 }, axis);
  ek_mat4_t trs = ek_transform_to_mat4((ek_transform_t){ ek_vec3_lerp(a, b, 0.5f), q, { radius, len, radius } });
  *out = trs;
  return true;
}

void ek_draw_cylinder(ek_t *e, ek_vec3_t a, ek_vec3_t b, f32 radius, ek_color_t color) {
  const ek_3d_api_t *s = ek_3d_shapes(e);
  ek_mat4_t m;
  if (s && ek_3d_between(a, b, radius, &m)) ek_draw_mesh_pro(e, s->cylinder, (ek_material_t){0}, m, color, 0);
}

void ek_draw_cone(ek_t *e, ek_vec3_t base, ek_vec3_t apex, f32 radius, ek_color_t color) {
  const ek_3d_api_t *s = ek_3d_shapes(e);
  ek_mat4_t m;
  if (s && ek_3d_between(base, apex, radius, &m)) ek_draw_mesh_pro(e, s->cone, (ek_material_t){0}, m, color, 0);
}

void ek_draw_capsule(ek_t *e, ek_vec3_t a, ek_vec3_t b, f32 radius, ek_color_t color) {
  ek_draw_cylinder(e, a, b, radius, color);
  ek_draw_sphere(e, a, radius, color);
  ek_draw_sphere(e, b, radius, color);
}

void ek_draw_plane(ek_t *e, ek_vec3_t center, ek_vec2_t size, ek_color_t color) {
  const ek_3d_api_t *a = ek_3d_shapes(e);
  if (!a) return;
  ek_mat4_t m = ek_mat4_mul(ek_mat4_translate(center), ek_mat4_scale((ek_vec3_t){ size.x, 1.0f, size.y }));
  ek_draw_mesh_pro(e, a->plane, (ek_material_t){0}, m, color, 0);
}

// The unit triangle (0,0,0), (1,0,0), (0,1,0) mapped onto a, b, c; its
// normal (+Z) follows through the cofactor in the shader.
void ek_draw_triangle_3d(ek_t *e, ek_vec3_t a, ek_vec3_t b, ek_vec3_t c, ek_color_t color) {
  const ek_3d_api_t *s = ek_3d_shapes(e);
  if (!s) return;
  ek_vec3_t u = ek_vec3_sub(b, a), v = ek_vec3_sub(c, a), n = ek_vec3_cross(u, v);
  if (ek_vec3_length_sq(n) == 0.0f) return;
  n = ek_vec3_normalize(n);
  ek_mat4_t m = { { { u.x, u.y, u.z, 0 }, { v.x, v.y, v.z, 0 }, { n.x, n.y, n.z, 0 }, { a.x, a.y, a.z, 1 } } };
  ek_draw_mesh_pro(e, s->triangle, s->two_sided, m, color, 0);
}

void ek_draw_quad_3d(ek_t *e, ek_vec3_t a, ek_vec3_t b, ek_vec3_t c, ek_vec3_t d, ek_color_t color) {
  ek_draw_triangle_3d(e, a, b, c, color);
  ek_draw_triangle_3d(e, a, c, d, color);
}

// The unit disk (XZ, radius 1) turned to face normal.
static ek_mat4_t ek_3d_facing(ek_vec3_t center, ek_vec3_t normal, f32 radius) {
  ek_vec3_t n = ek_vec3_length_sq(normal) > 0.0f ? ek_vec3_normalize(normal) : (ek_vec3_t){ 0, 1, 0 };
  return ek_transform_to_mat4((ek_transform_t){ center, ek_quat_from_to((ek_vec3_t){ 0, 1, 0 }, n), { radius, radius, radius } });
}

void ek_draw_circle_3d(ek_t *e, ek_vec3_t center, ek_vec3_t normal, f32 radius, ek_color_t color) {
  const ek_3d_api_t *s = ek_3d_shapes(e);
  if (!s || radius <= 0.0f) return;
  ek_draw_mesh_pro(e, s->disk, s->two_sided, ek_3d_facing(center, normal, radius), color, 0);
}

void ek_draw_ring_3d(ek_t *e, ek_vec3_t center, ek_vec3_t normal, f32 inner, f32 outer, ek_color_t color) {
  if (outer <= 0.0f) return;
  inner = ek_clampf(inner, 0.0f, outer);
  if (inner <= 0.0f) {
    ek_draw_circle_3d(e, center, normal, outer, color);
    return;
  }
  ek_vec3_t n = ek_vec3_length_sq(normal) > 0.0f ? ek_vec3_normalize(normal) : (ek_vec3_t){ 0, 1, 0 };
  ek_vec3_t u = ek_vec3_perpendicular(n), v = ek_vec3_cross(n, u);
  const u32 segments = 48;
  ek_vec3_t pi = ek_vec3_mad(center, u, inner), po = ek_vec3_mad(center, u, outer);
  for (u32 i = 1; i <= segments; i++) {
    f32 t = 2.0f * EK_PI * (f32)i / (f32)segments;
    ek_vec3_t dir = ek_vec3_add(ek_vec3_scale(u, ek_cosf(t)), ek_vec3_scale(v, ek_sinf(t)));
    ek_vec3_t qi = ek_vec3_mad(center, dir, inner), qo = ek_vec3_mad(center, dir, outer);
    ek_draw_quad_3d(e, pi, po, qo, qi, color);
    pi = qi;
    po = qo;
  }
}

// ---------------------------------------------------------------------------
// Billboards

void ek_draw_billboard_pro(ek_t *e, ek_texture_t texture, ek_rect_t src, ek_vec3_t position, ek_vec3_t up, ek_vec2_t size,
                           ek_vec2_t origin, f32 rotation, ek_color_t tint) {
  const ek_3d_api_t *a = ek_3d_shapes(e);
  if (!a || !texture.v) return;
  // The quad's axes: the camera's (all billboards parallel to the screen), or
  // turned about up to face it (trees).
  ek_vec3_t right = a->cam_right, axis = a->cam_up;
  if (ek_vec3_length_sq(up) > 0.0f) {
    axis = ek_vec3_normalize(up);
    ek_vec3_t side = ek_vec3_cross(axis, ek_vec3_negate(a->cam_forward));
    if (ek_vec3_length_sq(side) > 1e-8f) right = ek_vec3_normalize(side);
  }
  // Clockwise as the camera sees it.
  f32 rad = ek_radians(rotation), c = ek_cosf(rad), sn = ek_sinf(rad);
  ek_vec3_t rx = ek_vec3_sub(ek_vec3_scale(right, c), ek_vec3_scale(axis, sn));
  ek_vec3_t ry = ek_vec3_add(ek_vec3_scale(right, sn), ek_vec3_scale(axis, c));
  ek_vec3_t centre = ek_vec3_sub(position, ek_vec3_add(ek_vec3_scale(rx, origin.x), ek_vec3_scale(ry, origin.y)));
  ek_vec3_t n = ek_vec3_cross(rx, ry);
  ek_mat4_t m = { { { rx.x * size.x, rx.y * size.x, rx.z * size.x, 0 },
                    { ry.x * size.y, ry.y * size.y, ry.z * size.y, 0 },
                    { n.x, n.y, n.z, 0 },
                    { centre.x, centre.y, centre.z, 1 } } };
  u32 tw = ek_texture_width(e, texture), th = ek_texture_height(e, texture);
  f32 uv[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
  if (tw && th && src.width != 0.0f && src.height != 0.0f) {
    uv[0] = src.x / (f32)tw;
    uv[1] = src.y / (f32)th;
    uv[2] = src.width / (f32)tw;
    uv[3] = src.height / (f32)th;
    if (src.width < 0.0f) uv[0] -= uv[2]; // a negative size flips: it starts at the far edge
    if (src.height < 0.0f) uv[1] -= uv[3];
  }
  ek_render_mesh_draw_pro(e->render, (ek_render_mesh_h){ a->quad.v }, (ek_render_material_h){ a->billboard.v }, &m, tint,
                          EK_RENDER_MESH_NO_SHADOW, (ek_gpu_texture_h){ texture.v }, uv);
}

void ek_draw_billboard(ek_t *e, ek_texture_t texture, ek_vec3_t position, f32 size, ek_color_t tint) {
  u32 tw = ek_texture_width(e, texture), th = ek_texture_height(e, texture);
  if (!tw || !th) return;
  ek_vec2_t s = { size * (f32)tw / (f32)th, size };
  ek_draw_billboard_pro(e, texture, (ek_rect_t){0}, position, (ek_vec3_t){ 0, 0, 0 }, s, (ek_vec2_t){ 0, 0 }, 0.0f, tint);
}

// ---------------------------------------------------------------------------
// Debug drawing

void ek_debug_line_pro(ek_t *e, ek_vec3_t a, ek_vec3_t b, ek_color_t color, f32 width, bool on_top) {
  if (e->render) ek_render_line3d(e->render, a, b, color, width, on_top);
}

void ek_debug_line(ek_t *e, ek_vec3_t a, ek_vec3_t b, ek_color_t color) {
  ek_debug_line_pro(e, a, b, color, 0.0f, false);
}

static void ek_3d_box_edges(ek_t *e, const ek_vec3_t corners[8], ek_color_t color) {
  // Corner k has x from bit 0, y from bit 1, z from bit 2: edges join corners one bit apart.
  for (u32 k = 0; k < 8; k++) {
    for (u32 bit = 1; bit < 8; bit <<= 1) {
      if (!(k & bit)) ek_debug_line(e, corners[k], corners[k | bit], color);
    }
  }
}

void ek_debug_box(ek_t *e, ek_aabb_t box, ek_color_t color) {
  ek_vec3_t c[8];
  for (u32 k = 0; k < 8; k++) {
    c[k] = (ek_vec3_t){ (k & 1) ? box.max.x : box.min.x, (k & 2) ? box.max.y : box.min.y, (k & 4) ? box.max.z : box.min.z };
  }
  ek_3d_box_edges(e, c, color);
}

void ek_debug_box_transform(ek_t *e, ek_mat4_t transform, ek_color_t color) {
  ek_vec3_t c[8];
  for (u32 k = 0; k < 8; k++) {
    ek_vec3_t p = { (k & 1) ? 0.5f : -0.5f, (k & 2) ? 0.5f : -0.5f, (k & 4) ? 0.5f : -0.5f };
    c[k] = ek_mat4_transform_point(transform, p);
  }
  ek_3d_box_edges(e, c, color);
}

void ek_debug_circle(ek_t *e, ek_vec3_t center, ek_vec3_t normal, f32 radius, ek_color_t color) {
  ek_vec3_t n = ek_vec3_length_sq(normal) > 0.0f ? ek_vec3_normalize(normal) : (ek_vec3_t){ 0, 1, 0 };
  ek_vec3_t u = ek_vec3_perpendicular(n), v = ek_vec3_cross(n, u);
  const u32 segments = 48;
  ek_vec3_t prev = ek_vec3_mad(center, u, radius);
  for (u32 i = 1; i <= segments; i++) {
    f32 a = 2.0f * EK_PI * (f32)i / (f32)segments;
    ek_vec3_t p = ek_vec3_add(center, ek_vec3_add(ek_vec3_scale(u, radius * ek_cosf(a)), ek_vec3_scale(v, radius * ek_sinf(a))));
    ek_debug_line(e, prev, p, color);
    prev = p;
  }
}

void ek_debug_sphere(ek_t *e, ek_vec3_t center, f32 radius, ek_color_t color) {
  ek_debug_circle(e, center, (ek_vec3_t){ 1, 0, 0 }, radius, color);
  ek_debug_circle(e, center, (ek_vec3_t){ 0, 1, 0 }, radius, color);
  ek_debug_circle(e, center, (ek_vec3_t){ 0, 0, 1 }, radius, color);
}

void ek_debug_grid(ek_t *e, u32 lines, f32 spacing, ek_color_t color) {
  if (lines < 2) lines = 2;
  f32 half = 0.5f * (f32)(lines - 1) * spacing;
  for (u32 i = 0; i < lines; i++) {
    f32 t = -half + (f32)i * spacing;
    ek_debug_line(e, (ek_vec3_t){ t, 0, -half }, (ek_vec3_t){ t, 0, half }, color);
    ek_debug_line(e, (ek_vec3_t){ -half, 0, t }, (ek_vec3_t){ half, 0, t }, color);
  }
}

void ek_debug_axes(ek_t *e, ek_mat4_t transform, f32 size) {
  ek_vec3_t o = ek_mat4_transform_point(transform, (ek_vec3_t){ 0, 0, 0 });
  ek_debug_line_pro(e, o, ek_mat4_transform_point(transform, (ek_vec3_t){ size, 0, 0 }), EK_RED, 2.0f, false);
  ek_debug_line_pro(e, o, ek_mat4_transform_point(transform, (ek_vec3_t){ 0, size, 0 }), EK_GREEN, 2.0f, false);
  ek_debug_line_pro(e, o, ek_mat4_transform_point(transform, (ek_vec3_t){ 0, 0, size }), EK_BLUE, 2.0f, false);
}

void ek_debug_frustum(ek_t *e, ek_mat4_t view_projection, ek_color_t color) {
  ek_mat4_t inv = ek_mat4_invert(view_projection);
  ek_vec3_t c[8];
  for (u32 k = 0; k < 8; k++) {
    // Corner k: x from bit 0, y from bit 1, near (bit 2 clear: depth 1) or far.
    f32 z = (k & 4) ? 0.0f : 1.0f;
    ek_vec4_t p = ek_mat4_mul_vec4(inv, (ek_vec4_t){ (k & 1) ? 1.0f : -1.0f, (k & 2) ? 1.0f : -1.0f, z, 1.0f });
    if (ek_absf(p.w) < 1e-6f) { // an infinite projection's far plane: a little way out instead
      p = ek_mat4_mul_vec4(inv, (ek_vec4_t){ (k & 1) ? 1.0f : -1.0f, (k & 2) ? 1.0f : -1.0f, 1e-3f, 1.0f });
    }
    c[k] = (ek_vec3_t){ p.x / p.w, p.y / p.w, p.z / p.w };
  }
  ek_3d_box_edges(e, c, color);
}

void ek_debug_arrow(ek_t *e, ek_vec3_t from, ek_vec3_t to, ek_color_t color) {
  ek_vec3_t d = ek_vec3_sub(to, from);
  f32 len = ek_vec3_length(d);
  if (len <= 0.0f) return;
  ek_debug_line(e, from, to, color);
  ek_vec3_t n = ek_vec3_scale(d, 1.0f / len), u = ek_vec3_perpendicular(n), v = ek_vec3_cross(n, u);
  f32 head = 0.2f * len;
  ek_vec3_t back = ek_vec3_mad(to, n, -head);
  for (u32 i = 0; i < 4; i++) {
    ek_vec3_t side = (i & 1) ? v : u;
    ek_debug_line(e, to, ek_vec3_mad(back, side, (i & 2) ? -0.4f * head : 0.4f * head), color);
  }
}

// ---------------------------------------------------------------------------
// Environments: baked here across lanes (render/ek_environment.h does the
// math), uploaded by the renderer. Tasks are row chunks: level 0 first, then
// every prefiltered level's rows in one list.

#define EK_3D_ENV_ROWS 4u     // rows a task
#define EK_3D_ENV_SAMPLES 128u // GGX directions a texel at level 1, doubling per level up to 4x: rough lobes
                              // are wide, so a small bright sun needs more of them; their levels are small

typedef struct {
  u32 level, first, last;
} ek_3d_env_task_t;

typedef struct {
  ek_env_t *env;
  const ek_env_sky_t *sky; // or the image:
  const ek_image_hdr_t *image;
  const ek_3d_env_task_t *tasks;
} ek_3d_env_job_t;

static void ek_3d_env_fill(void *ctx, u64 index) {
  const ek_3d_env_job_t *job = ctx;
  const ek_3d_env_task_t *t = &job->tasks[index];
  if (job->sky) ek_env_fill_sky(job->env, job->sky, t->first, t->last);
  else ek_env_fill_image(job->env, job->image->rgb, job->image->width, job->image->height, t->first, t->last);
}

static void ek_3d_env_prefilter(void *ctx, u64 index) {
  const ek_3d_env_job_t *job = ctx;
  const ek_3d_env_task_t *t = &job->tasks[index];
  ek_env_prefilter(job->env, t->level, t->first, t->last, EK_3D_ENV_SAMPLES << EK_MIN(t->level - 1u, 2u));
}

static ek_environment_t ek_3d_env_bake(ek_t *e, u32 width, const ek_env_sky_t *sky, const ek_image_hdr_t *image) {
  u64 t0 = ek_platform_time_ns();
  // The bake's memory: both chains in floats (8/3 of level 0), gone after the upload.
  ek_arena_t *arena = ek_arena_create((u64)width * (width / 2u) * 16u * 3u + EK_MB(1));
  if (!arena) return (ek_environment_t){0};
  ek_env_t env;
  ek_env_init(&env, arena, width);
  ek_3d_env_task_t *tasks = EK_PUSH_ARRAY(arena, ek_3d_env_task_t, env.height * env.levels + 1u);
  ek_3d_env_job_t job = { .env = &env, .sky = sky, .image = image, .tasks = tasks };
  u32 n = 0;
  for (u32 y = 0; y < env.height; y += EK_3D_ENV_ROWS) tasks[n++] = (ek_3d_env_task_t){ 0, y, EK_MIN(y + EK_3D_ENV_ROWS, env.height) };
  ek_lane_assist(ek_3d_env_fill, &job, n);
  if (sky) ek_env_set_sun(&env, sky);
  ek_env_source_mips(&env);
  n = 0;
  for (u32 k = 1; k < env.levels; k++) {
    u32 h = ek_env_level_height(&env, k);
    for (u32 y = 0; y < h; y += EK_3D_ENV_ROWS) tasks[n++] = (ek_3d_env_task_t){ k, y, EK_MIN(y + EK_3D_ENV_ROWS, h) };
  }
  ek_lane_assist(ek_3d_env_prefilter, &job, n);
  ek_env_irradiance(&env);
  ek_render_environment_h h = ek_render_environment_create(e->render, &env);
  ek_arena_destroy(arena);
  EK_LOG(EK_LOG_DEBUG, "3d", "environment {}x{}, {} levels, baked in {} ms", sp_fmt_uint(env.width), sp_fmt_uint(env.height),
         sp_fmt_uint(env.levels), sp_fmt_float((f64)(ek_platform_time_ns() - t0) * 1e-6));
  return (ek_environment_t){ h.v };
}

static bool ek_3d_env_unset(ek_color_t c) {
  return !c.r && !c.g && !c.b && !c.a;
}

static void ek_3d_env_linear(ek_color_t c, f32 scale, f32 out[3]) {
  const u8 v[3] = { c.r, c.g, c.b };
  for (u32 i = 0; i < 3; i++) {
    f32 x = (f32)v[i] / 255.0f;
    out[i] = (x <= 0.04045f ? x / 12.92f : ek_powf((x + 0.055f) / 1.055f, 2.4f)) * scale;
  }
}

ek_environment_t ek_environment_sky(ek_t *e, const ek_sky_t *sky) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing && "environments are made on lane 0, outside ek_draw_begin/end");
  if (!e->render) return (ek_environment_t){0};
  ek_3d_api(e);
  const ek_sky_t none = {0}, *c = sky ? sky : &none;
  f32 k = c->intensity > 0.0f ? c->intensity : 1.0f;
  bool clear_day = ek_3d_env_unset(c->zenith) && ek_3d_env_unset(c->horizon) && ek_3d_env_unset(c->ground);
  ek_env_sky_t s = { .sun_direction = c->sun_direction, .sun_size = ek_radians(c->sun_size > 0.0f ? c->sun_size : 2.0f) };
  ek_3d_env_linear(clear_day ? EK_COLOR(78, 128, 205, 255) : c->zenith, k, s.zenith);
  ek_3d_env_linear(clear_day ? EK_COLOR(200, 214, 228, 255) : c->horizon, k, s.horizon);
  ek_3d_env_linear(clear_day ? EK_COLOR(72, 66, 60, 255) : c->ground, k, s.ground);
  ek_3d_env_linear(ek_3d_env_unset(c->sun_color) ? EK_WHITE : c->sun_color, 40.0f * (c->sun_intensity > 0.0f ? c->sun_intensity : 1.0f) * k, s.sun);
  u32 size = c->size ? c->size : 512u;
  if (size < 16u || size > 4096u || (size & (size - 1u))) {
    EK_LOG(EK_LOG_WARN, "3d", "ek_sky_t.size {}: a power of two from 16 to 4096; using 512", sp_fmt_uint(size));
    size = 512u;
  }
  return ek_3d_env_bake(e, size, &s, NULL);
}

ek_environment_t ek_environment_load(ek_t *e, const char *path) {
  EK_ASSERT(ek_lane_idx() == 0 && !e->drawing && "environments are made on lane 0, outside ek_draw_begin/end");
  if (!e->render) return (ek_environment_t){0};
  ek_3d_api(e);
  sp_str_t name = sp_cstr_as_str(path ? path : "");
  // Its own arena (reserved, committed as used): an 8k photo is 400 MB of floats, past a lane's scratch.
  ek_arena_t *arena = ek_arena_create(EK_GB(2));
  if (!arena) return (ek_environment_t){0};
  sp_mem_slice_t file;
  ek_image_hdr_t image = {0};
  ek_err_t err = ek_platform_read_data(e->platform, arena, name, &file);
  if (err == EK_OK) err = ek_image_decode_hdr(arena, file, &image);
  ek_environment_t out = {0};
  if (err != EK_OK) {
    EK_LOG(EK_LOG_ERROR, "3d", "environment {}: {}", sp_fmt_str(name), sp_fmt_cstr(ek_err_name(err)));
  } else {
    u32 width = 16u; // the largest power of two the photo fills, up to 1024
    while (width < 1024u && width * 2u <= image.width) width *= 2u;
    out = ek_3d_env_bake(e, width, NULL, &image);
  }
  ek_arena_destroy(arena);
  return out;
}

void ek_environment_unload(ek_t *e, ek_environment_t environment) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (e->render) ek_render_environment_destroy(e->render, (ek_render_environment_h){ environment.v });
}

// ---------------------------------------------------------------------------
// 2D <-> 3D shape/mesh bridge

ek_shape_t ek_shape_from_mesh(ek_arena_t *arena, const ek_mesh_data_t *mesh, ek_mat4_t mvp, ek_rect_t viewport) {
  ek_temp_t temp = ek_scratch_begin(arena);
  ek_mesh_projection_t proj = ek_mesh_project_2d(temp.arena, mesh, mvp, viewport);
  ek_shape_t s = ek_shape_make(arena, EK_MAX(proj.point_count + 8u, 32u));
  for (u32 l = 0, at = 0; l < proj.loop_count; l++) {
    u32 end = proj.loop_ends[l];
    if (end > at + 2u) ek_shape_polygon(&s, proj.points + at, end - at, true);
    at = end;
  }
  ek_temp_end(temp);
  return s;
}

ek_mesh_data_t ek_mesh_data_from_shape(ek_arena_t *arena, const ek_shape_t *shape, f32 world_scale, f32 depth) {
  if (!arena || !shape) return (ek_mesh_data_t){0};
  u32 nc = ek_shape_contours(shape);
  if (!nc) return (ek_mesh_data_t){0};
  f32 tol = EK_MAX(shape->bounds.width, shape->bounds.height) * 0.004f;
  if (tol < 0.25f) tol = 0.25f;

  ek_temp_t temp = ek_scratch_begin(arena);
  u32 total = 0;
  for (u32 c = 0; c < nc; c++) total += ek_shape_flatten(shape, c, tol, NULL, 0);
  if (total < 3u) { ek_temp_end(temp); return (ek_mesh_data_t){0}; }
  ek_vec2_t *pts = EK_PUSH_ARRAY(temp.arena, ek_vec2_t, total);
  u32 *ends = EK_PUSH_ARRAY(temp.arena, u32, nc);
  u32 at = 0;
  for (u32 c = 0; c < nc; c++) {
    u32 n = ek_shape_flatten(shape, c, tol, pts + at, total - at);
    at += n;
    ends[c] = at;
  }
  ek_mesh_data_t md = ek_mesh_from_polygons(arena, pts, ends, nc, world_scale, depth, true);
  ek_temp_end(temp);
  return md;
}

ek_mesh_t ek_mesh_from_shape(ek_t *e, const ek_shape_t *shape, f32 world_scale, f32 depth) {
  EK_ASSERT(ek_lane_idx() == 0);
  if (!e->render || !shape) return (ek_mesh_t){0};
  ek_temp_t temp = ek_scratch_begin(NULL);
  ek_mesh_data_t md = ek_mesh_data_from_shape(temp.arena, shape, world_scale, depth);
  ek_mesh_t out = md.vertex_count ? ek_mesh_create(e, &md) : (ek_mesh_t){0};
  ek_temp_end(temp);
  return out;
}
