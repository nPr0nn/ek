#ifndef EK_EXTEND_H
#define EK_EXTEND_H

// For engine extensions: code that brings its own GPU passes and shaders (a
// voxel renderer, say) in its own translation units, without including
// ek_engine.c. Other games don't need it: ek.h is the whole API for them
// (post effects, scene programs and compute included).
//
// An extension's frame:
//
//   ek_game_frame    ek_draw_begin(e);
//                    ek_gpu_cmd_t *cmd = ek_extend_cmd(e);         NULL: this frame draws nothing
//                    ek_gpu_transient_alloc(cmd, bytes) ...        any lane: draw lists, data to upload
//                    ek_draw_texture(e, its output, ...);          under the game's own 2D and UI
//                    ek_draw_end(e);
//   after it         its passes function, on lane 0: uploads (ek_gpu_buffer_upload_regions ...), then passes that
//                    draw into its own textures. The engine's 2D and 3D passes come after them.

#include "ek.h"
#include "gpu/ek_gpu.h"

// The GPU interface ek_window_open started; NULL before it, and in builds that failed to start one.
ek_gpu_t *ek_extend_gpu(ek_t *e);

// This frame's commands, between ek_draw_begin and ek_draw_end, for ek_gpu_transient_alloc from any lane. NULL when no
// frame slot came free: nothing is drawn or uploaded this frame, keep what was going to be.
ek_gpu_cmd_t *ek_extend_cmd(ek_t *e);

// Records passes every frame that has commands, from the next ek_draw_begin on: lane 0, outside passes, the other lanes
// waiting. visible: the window takes this frame; false (minimized, resizing): upload what has to be, skip the drawing.
// Never record a pass into the window's image: draw the output texture with ek.h. Up to EK_RENDER_MAX_PASSES (8), in
// the order they were added. Lane 0, outside ek_draw_begin/end.
typedef void ek_extend_passes_fn_t(ek_gpu_cmd_t *cmd, bool visible, void *user);
bool ek_extend_passes_add(ek_t *e, ek_extend_passes_fn_t *fn, void *user);
void ek_extend_passes_remove(ek_t *e, ek_extend_passes_fn_t *fn, void *user);

// A cooked shader from packaged data, by its path without the extension ("data/voxel/terrain": the backend adds .spv or
// .wgsl). 0 and a log on failure; destroy it with ek_gpu_shader_destroy once its pipelines are made. Lane 0.
ek_gpu_shader_h ek_extend_shader(ek_t *e, const char *path);
// Changes when that file does (its size and time), for reloading shaders while the program runs; 0: no such file.
u64 ek_extend_shader_stamp(ek_t *e, const char *path);

// ek.h's textures are ek_gpu.h's: make a target with ek_render_target_create, render into it in a pass, and draw it with
// ek_draw_texture. (Not the other way round: ek.h knows nothing of textures made with ek_gpu_texture_create.)
static inline ek_gpu_texture_h ek_extend_texture(ek_texture_t texture) { return (ek_gpu_texture_h){ texture.v }; }

#endif
