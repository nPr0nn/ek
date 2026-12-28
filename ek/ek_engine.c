// The unity root: the whole engine is this one translation unit, included in
// layer order. The build script picks backends with EK_PLATFORM_*, EK_WSI_*
// and EK_GPU_* defines.
//
// EK_BASE_ONLY stops after the base layer, the OS side of the platform and
// the pure services (input, images); tests use it and bring their own main.
// EK_CORE_ONLY (with EK_BASE_ONLY) stops before the services: the base layer
// and the platform's OS side, for build-time programs that bring the few parts
// they use (the cooker: ek/cook/ek_cook.c), and so compile in a moment.
//
// Parts a game can leave out (./build -DEK_NO_VIDEO ...), and then delete:
//   EK_NO_VIDEO  capture and playback: ek/video, api/ek_capture_api.c, api/ek_video_api.c,
//                gpu/vulkan/ek_gpu_vulkan_video.c, _vendors/minih264, _vendors/pl_mpeg
//   EK_NO_LATEX  LaTeX math: ek/text/latex/*.c, api/ek_latex_api.c, _vendors/fonts/latinmodern-math.otf
//   EK_NO_PHYSICS 2D and 3D physics: ek/physics/, api/ek_physics_api.c
//   EK_NO_WORLD  entities and components: ek/world

// L1 base and the L0 interface
#include "base/ek_base.h"
#include "base/ek_arena.h"
#include "base/ek_handle.h"
#include "base/ek_log.h"
#include "base/ek_math.h"
#include "base/ek_color.h"
#include "base/ek_noise.h"
#include "base/ek_raster.h"
#include "base/ek_lane.h"
#include "base/ek_hash.h"
#include "base/ek_base64.h"
#include "base/ek_random.h"
#include "base/ek_deflate.h"
#include "base/ek_sort.h"
#include "base/ek_path.h"
#include "base/ek_number.h"
#include "base/ek_reflect.h"
#include "base/ek_pixel_font.h"
#include "platform/ek_platform.h"
#include "platform/ek_platform_pads.h"
#include "platform/ek_platform_io.h"
#include "platform/ek_platform_audio.h"

#include "base/ek_base.c"
#include "base/ek_arena.c"
#include "base/ek_handle.c"
#include "base/ek_log.c"
#include "base/ek_lane.c"
#include "base/ek_hash.c"
#include "base/ek_base64.c"
#include "base/ek_random.c"
#include "base/ek_deflate.c"
#include "base/ek_sort.c"
#include "base/ek_path.c"
#include "base/ek_color.c"
#include "base/ek_noise.c"
#include "base/ek_number.c"
#include "base/ek_reflect.c"
#include "base/ek_reflect_json.c"
#include "base/ek_reflect_pack.c"

// L0 platform backend
#include "platform/ek_platform_common.c"
#include "platform/ek_platform_pads.c"
#include "platform/ek_platform_playstation.c"
#if defined(EK_PLATFORM_LINUX)
  #include "platform/linux/ek_platform_linux.c"
  #include "platform/linux/ek_platform_linux_net.c"
#elif defined(EK_PLATFORM_WIN32)
  #if defined(EK_WIN32_NOCRT)
    #include "platform/win32/ek_win32_nocrt.c"
  #endif
  #include "platform/win32/ek_platform_win32.c"
  #include "platform/win32/ek_platform_win32_net.c"
#elif defined(EK_PLATFORM_WEB)
  #include "platform/web/ek_libc_shim.c"
  #include "platform/web/ek_platform_web.c"
#else
  #error "no platform: build with -DEK_PLATFORM_LINUX, -DEK_PLATFORM_WIN32 or -DEK_PLATFORM_WEB"
#endif

#if !defined(EK_CORE_ONLY)

// L2 services with no OS calls, so they build with the base layer for tests:
// input, images, text (fonts, shaping, layout), vector
// shapes and SVG, and audio (the mixer and decoders).
#include "image/ek_image.h"
#include "image/ek_image.c"
#include "image/ek_image_resize.c"
#include "image/ek_image_draw.c"
#include "image/ek_image_fill.c"
#include "image/ek_image_filter.c"
#include "image/ek_image_palette.c"
#include "image/ek_image_gif.c"
#include "image/ek_qoi.h"
#include "image/ek_qoi.c"
#include "image/ek_image_codec.c"
#include "text/ek_ttf.h"
#include "text/ek_ttf.c"
#include "text/ek_ttf_cff.c"
#include "text/ek_ttf_var.c"
#include "text/ek_text.h"
#include "text/ek_truetype.c"
#include "text/ek_kb.c"
#include "text/ek_text.c"
#include "text/ek_raster.c"
#include "text/ek_field.c"
#include "text/ek_atlas.c"
#include "text/ek_slug.c"
#include "vector/ek_vector.h"
#include "vector/ek_shape.c"
#include "vector/ek_morph.c"
#include "vector/ek_svg.c"
#include "text/latex/ek_latex.h"
#if !defined(EK_NO_LATEX)
  #include "text/latex/ek_latex_parse.c"
  #include "text/latex/ek_latex_layout.c"
#endif
#include "net/ek_net.h"
#include "net/ek_net.c"
#include "anim/ek_anim.h"
#include "anim/ek_anim.c"
#include "anim/ek_sprite_anim.h"
#include "anim/ek_sprite_anim.c"
#include "anim/ek_particles.h"
#include "anim/ek_particles.c"
#include "tile/ek_tilemap.h"
#include "tile/ek_tilemap.c"
#if !defined(EK_NO_VIDEO)
  #include "video/ek_video.h"
  #include "video/ek_yuv.c"
  #include "video/ek_aac.c"
  #include "video/ek_mp4.c"
  #include "video/ek_mpeg1.c"
  #if defined(EK_VIDEO_H264) // the build program's: desktop builds encode H.264 (minih264e needs a C library)
    #include "video/ek_h264.c"
  #endif
#endif
#include "render/ek_mesh.h"
#include "render/ek_mesh.c"
#include "render/ek_mesh_morph.c"
#include "render/ek_surfel.h"
#include "render/ek_surfel.c"
#include "render/ek_environment.h"
#include "render/ek_environment.c"
#include "render/ek_dynres.h"
#include "render/ek_dynres.c"
#include "asset/ek_model.h"
#include "asset/ek_model.c"
#include "input/ek_input.h"
#include "input/ek_input.c"
#include "input/ek_action.h"
#include "input/ek_action.c"
#include "input/ek_input_script.h"
#include "input/ek_input_script.c"
#include "audio/ek_audio.h"
#include "audio/ek_wav.c"
#include "audio/ek_qoa.c"
#include "audio/ek_vorbis.c"
#include "audio/ek_mp3.c"
#include "audio/ek_mp3_encode.c"
#include "audio/ek_audio_encode.c"
#include "audio/ek_dsp.h"
#include "audio/ek_dsp.c"
#include "audio/ek_fx.c"
#include "audio/ek_synth.c"
#include "audio/ek_audio_decoder.c"
#include "audio/ek_mixer.c"
#include "audio/ek_spatial.c"
#if !defined(EK_NO_PHYSICS)
  #include "physics/2d/ek_phys2d.c"
#endif
// L3: pure too.
#if !defined(EK_NO_WORLD)
  #include "world/ek_world.h"
  #include "world/ek_world.c"
  #include "world/ek_world_query.c"
  #include "world/ek_world_tree.c"
  #include "world/ek_world_copy.c"
#endif
// The UI's core and widgets are pure too (L4, but no engine calls): tests
// drive them without a window. ek_ui_engine.c, below, connects them to ek.h.
#include "ek.h"
#include "ui/ek_ui_core.c"
#include "ui/ek_ui_layout.c"
#include "ui/ek_ui_widgets.c"
#include "ui/ek_ui_text.c"
#include "ui/ek_ui_popup.c"
#include "ui/ek_ui_window.c"
#include "ui/ek_ui_table.c"
#include "ui/ek_ui_controls.c"
#include "ui/ek_ui_keyboard.c"
#include "ui/ek_ui_inspect.c"

#if !defined(EK_BASE_ONLY)

  #include "platform/ek_platform_io.c"
  #if defined(EK_PLATFORM_LINUX)
    #include "platform/linux/ek_platform_linux_pads.c"
    #if defined(EK_WSI_X11)
      #include "platform/linux/ek_platform_x11.c"
    #endif
    #if defined(EK_WSI_WAYLAND)
      #include "platform/linux/ek_platform_wayland.c"
    #endif
    #if !defined(EK_WSI_X11) && !defined(EK_WSI_WAYLAND)
      #error "Linux needs a window system: build with -DEK_WSI_X11 and/or -DEK_WSI_WAYLAND"
    #endif
  #elif defined(EK_PLATFORM_WIN32)
    #include "platform/win32/ek_platform_win32_window.c"
    #include "platform/win32/ek_platform_win32_pads.c"
  #endif
  // Audio devices: the build script defines EK_AUDIO_* for the target's backends (none needs a header).
  #if defined(EK_AUDIO_PIPEWIRE)
    #include "platform/linux/ek_audio_pipewire.c"
  #endif
  #if defined(EK_AUDIO_ALSA)
    #include "platform/linux/ek_audio_alsa.c"
  #endif
  #if defined(EK_AUDIO_WASAPI)
    #include "platform/win32/ek_audio_wasapi.c"
  #endif
  #if defined(EK_AUDIO_WEB)
    #include "platform/web/ek_audio_web.c"
  #endif
  #include "platform/ek_platform_audio.c"

  // L2 services
  #include "gpu/ek_gpu.h"
  #if defined(EK_GPU_VULKAN)
    #include "gpu/vulkan/ek_gpu_vulkan.c"
  #elif defined(EK_GPU_WEBGPU)
    #include "gpu/webgpu/ek_gpu_webgpu.c"
  #else
    #error "no GPU backend: build with -DEK_GPU_VULKAN or -DEK_GPU_WEBGPU"
  #endif
  #include "render/ek_render.h"
  #include "render/ek_render.c"
  #include "render/ek_render_mesh.c"
  #include "render/ek_render_splat.c"
  #include "render/ek_render_program3d.c"

  // L4 API
  #include "ek.h"
  #include "api/ek_hot.h"
  #include "api/ek_automation.c"
  #include "api/ek_frame_time.h"
  #include "api/ek_api.c"
  #include "ek_extend.h"
  #include "api/ek_extend_api.c"
  #include "api/ek_text_api.c"
  #include "api/ek_shapes_api.c"
  #include "api/ek_kit_api.c"
  #include "api/ek_svg_api.c"
  #include "api/ek_net_api.c"
  #include "api/ek_image_api.c"
  #include "ui/ek_ui_engine.c"
  #include "ui/ek_ui_files.c"
  #include "ui/ek_ui_charts.c"
  #include "api/ek_files_api.c"
  #include "api/ek_audio_api.c"
  #if defined(EK_NO_VIDEO)
    #include "api/ek_no_video.c"
  #else
    #include "api/ek_capture_api.c"
    #include "api/ek_video_api.c"
  #endif
  #include "api/ek_3d_api.c"
  #if !defined(EK_NO_LATEX)
    #include "api/ek_latex_api.c"
  #endif
  #include "api/ek_model_api.c"
  #include "api/ek_splat_api.c"
  #include "api/ek_shader_api.c"
  #if !defined(EK_NO_PHYSICS)
    #include "api/ek_physics_api.c"
  #endif
  #include "api/ek_reload_assets.c"

#endif

#endif // EK_CORE_ONLY

// The vendored libraries' implementations: an object of their own when the builder builds the engine
// (-DEK_VENDORS_SEPARATE), here in a one-file build.
#if !defined(EK_VENDORS_SEPARATE)
  #include "ek_vendors.c"
#endif
