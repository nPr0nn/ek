// Sample 02: a triangle. One pipeline and no vertex buffer; the vertex shader
// (triangle.bento, compiled by the build script to data/triangle.spv for Vulkan
// and data/triangle.wgsl for WebGPU) places the corners itself. Esc quits.
// triangle.slang is the same shader in Slang: ./build -slang 02_triangle
// compiles it instead, to the same pixels.
//
// Like sample 01, this is its own unity root and uses engine internals.
#include "ek_engine.c"

typedef struct {
  ek_gpu_pipeline_h pipeline;
} triangle_t;

void *ek_game_init(ek_t *e) {
  if (!ek_window_open(e, 1280, 720, "ek 02 triangle")) return NULL;
  triangle_t *t = EK_PUSH(e->arena, triangle_t);

  ek_temp_t temp = ek_scratch_begin(NULL);
  c8 path_buf[64];
  sp_str_r path = sp_fmt_buf(path_buf, sizeof(path_buf), "data/triangle{}", sp_fmt_str(ek_gpu_shader_extension(e->gpu)));
  sp_mem_slice_t code = {0};
  ek_err_t err = path.err ? EK_ERR_NOT_FOUND : ek_platform_read_data(e->platform, temp.arena, path.value, &code);
  ek_gpu_shader_h shader = {0};
  if (err) {
    EK_LOG(EK_LOG_ERROR, "triangle", "could not read {}: {}", sp_fmt_str(path.value), sp_fmt_cstr(ek_err_name(err)));
  } else {
    shader = ek_gpu_shader_create(e->gpu, &(ek_gpu_shader_desc_t){ .code = code });
  }
  ek_temp_end(temp);

  if (shader.v) {
    t->pipeline = ek_gpu_pipeline_create(e->gpu, &(ek_gpu_pipeline_desc_t){
      .vertex = { shader, sp_str_lit("vertex_main") },
      .fragment = { shader, sp_str_lit("fragment_main") },
      .color_formats = { ek_gpu_swapchain_format(e->gpu) },
      .color_count = 1,
    });
    ek_gpu_shader_destroy(e->gpu, shader);
  }

  if (!t->pipeline.v) {
    e->failed = true;
    ek_quit(e);
  }
  return t;
}

void ek_game_frame(ek_t *e, void *state) {
  triangle_t *t = state;

  if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);

  ek_window_state_t w = ek_platform_window_state(e->platform);
  if (w.minimized) return;
  ek_gpu_cmd_t *cmd = ek_gpu_frame_begin(e->gpu);
  if (!cmd) return;
  if (!ek_gpu_frame_acquire(e->gpu, cmd, ek_screen_width(e), ek_screen_height(e))) {
    ek_gpu_frame_end(e->gpu, cmd); // nothing to draw into this frame
    return;
  }

  ek_gpu_pass_begin(cmd, &(ek_gpu_pass_desc_t){
    .colors[0] = {
      .texture = ek_gpu_swapchain_texture(e->gpu),
      .load = EK_GPU_LOAD_CLEAR,
      .clear = { 0.02f, 0.32f, 0.03f, 1.0f },
    },
    .color_count = 1,
  });
  ek_gpu_set_pipeline(cmd, t->pipeline);
  ek_gpu_draw(cmd, 3, 1, 0, 0);
  ek_gpu_pass_end(cmd);
  ek_gpu_frame_end(e->gpu, cmd);
}

void ek_game_shutdown(ek_t *e, void *state) {
  triangle_t *t = state;
  if (!t) return;
  ek_gpu_pipeline_destroy(e->gpu, t->pipeline);
}
