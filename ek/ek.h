#ifndef EK_H
#define EK_H

// The public API: the only header a game includes. One flat ek_
// namespace, plain structs and begin/end pairs, with an explicit context, so
// nothing is global and every call works from any lane.

#include "base/ek_base.h"
#include "base/ek_lane.h"
#include "base/ek_math.h"
#include "base/ek_random.h"
#include "base/ek_hash.h"
#include "base/ek_base64.h"
#include "base/ek_deflate.h"
#include "base/ek_path.h"
#include "base/ek_number.h"
#include "base/ek_reflect.h"
#include "base/ek_sort.h"
#include "input/ek_input.h"
#include "input/ek_action.h"
#include "audio/ek_audio.h"
#include "net/ek_net.h"
#include "audio/ek_dsp.h"
#include "image/ek_image.h"
#include "render/ek_mesh.h"
#include "vector/ek_vector.h"
#include "text/latex/ek_latex.h"
#include "anim/ek_anim.h"
#include "anim/ek_sprite_anim.h"
#include "anim/ek_particles.h"
#include "tile/ek_tilemap.h"

typedef struct ek ek_t;

// A game exports these three; the platform calls them through the engine.
// init returns the game's state, which comes back in frame and shutdown.
//
// All three run on lane 0 while the other lanes wait at a barrier, so game
// code needs no locks. To spread work across cores, hand it to those lanes
// with ek_lane_assist(fn, ctx, count) (ek_lane.h); draw calls, once they
// exist, record from any lane.
//
// In desktop hot-reload builds (-hot), a game may also export two optional
// hooks: ek_game_before_reload(ek_t *e, void *state) and
// ek_game_after_reload(ek_t *e, void *state).
//
// With EK_GAME_STATE(game_t) at the end of main.c, game_t being the struct init returns, described with EK_REFLECT, a
// hot reload also survives changes to it: fields keep their values by name, new ones are zero (or what
// ek_game_after_reload sets). The state moves then: a pointer kept to it, or into it, is stale. What the state only
// points to isn't converted.
#define EK_GAME_STATE(T)                                                                            \
  const ek_type_t *ek_game_state_type(void);                                                         \
  const ek_type_t *ek_game_state_type(void) { return EK_TYPE(T); }                                   \
  struct ek_game_state_##T
void *ek_game_init(ek_t *e);
void  ek_game_frame(ek_t *e, void *state);
void  ek_game_shutdown(ek_t *e, void *state);

// How frames reach the screen; each falls back to the next the driver has.
// The web always presents at the display's rate.
typedef enum {
  EK_PRESENT_VSYNC = 0,   // no tearing, frames at the display's rate
  EK_PRESENT_LOW_LATENCY, // no tearing, the newest frame at each refresh (renders faster than the display)
  EK_PRESENT_IMMEDIATE,   // no waiting: least lag, may tear
} ek_present_t;

// How a canvas fills the window.
typedef enum {
  EK_CANVAS_DEFAULT = 0, // no canvas, unless a canvas size is given: then INTEGER
  EK_CANVAS_INTEGER,     // the largest whole scale that fits, nearest filtering: pixel-perfect pixel art
  EK_CANVAS_FIT,         // as large as fits, keeping the aspect ratio, linear filtering
  EK_CANVAS_STRETCH,     // fills the window, distorting it
} ek_canvas_scale_t;

// How the window opens. Zeroed fields mean the defaults: a 1280x720 decorated,
// opaque, fixed-size window the window manager places (tiling ones float and
// center it). Sizes and positions are logical units, multiplied by the
// display's content scale.
//
// An option the platform can't honour logs a warning and the window opens
// without it: no positions on Wayland, the web, mobile or consoles; no
// decorations to remove on the web; transparency only with a compositor on
// X11. Window managers may still refuse an option (a tiling one places
// windows itself). Options that contradict each other log a warning too.
typedef struct {
  const char *title;
  u32 width, height;         // each 0: 1280 and 720
  bool resizable;            // tiling window managers tile resizable windows
  u32 min_width, min_height; // 0: no limit; resizable windows only (a warning otherwise)
  u32 max_width, max_height; // 0: no limit; resizable windows only
  bool centered;             // on the monitor the pointer is on
  bool positioned;           // client area's top left at (x, y) on the desktop; implied by a non-zero x or y
  s32 x, y;
  bool fullscreen;           // borderless, covering the monitor
  bool maximized;
  bool undecorated;          // no title bar or borders
  bool transparent;          // clear with alpha < 1 (premultiplied) to see the desktop through
  bool always_on_top;
  ek_present_t present;      // vsync (the default), low latency or immediate; EK_VSYNC=0 forces immediate
  // A canvas (virtual resolution): the game draws at canvas_width x
  // canvas_height pixels and the engine scales that into the window,
  // letterboxed. Setting a size or a scale makes one:
  //   size, no scale:  INTEGER scaling
  //   scale, no size:  the window's width x height (logical, as opened)
  //   one side only:   the other from the window's aspect ratio
  //   neither:         no canvas, draw at window pixels
  u32 canvas_width, canvas_height;
  ek_canvas_scale_t canvas_scale; // integer, fit or stretch
  ek_color_t canvas_bars;         // the letterbox bars (zero: black)
} ek_window_config_t;

// Opens the window and starts the GPU for it. On failure it logs why and the
// engine stops after the current call.
bool ek_window_open(ek_t *e, u32 width, u32 height, const char *title);
bool ek_window_open_pro(ek_t *e, const ek_window_config_t *config);

// Time. All of it is game time, built from frame times: a replay gets the
// recorded ones, so everything below repeats exactly.
f32  ek_frame_dt(ek_t *e);    // seconds since the previous frame, at most 0.25 (a breakpoint doesn't jump the game)
f64  ek_time(ek_t *e);        // seconds of game time since the first frame
u64  ek_frame_index(ek_t *e); // 0 for the first ek_game_frame
f32  ek_fps(ek_t *e);         // frames per second over the last 64 frames (frames that waited for input don't count)
ek_arena_t *ek_arena(ek_t *e); // the game's persistent arena (survives hot reloads; reset on soft restart)
void ek_quit(ek_t *e);        // stop after this frame

// Hot reload queries (desktop -hot builds; always false / 0 in static builds).
bool ek_hot_reloaded(ek_t *e);     // true on the first frame after a code reload
u32  ek_hot_reload_count(ek_t *e); // number of code reloads since launch

// Frame pacing: at most hz frames a second (0: no limit, the default; vsync
// still paces a window). Desktop sleeps the rest of each frame; the web
// skips display frames, so there the rate is the display's divided down.
void ek_frame_set_target(ek_t *e, f32 hz);
f32  ek_frame_target(ek_t *e); // the current target in hz; 0: none

// Evens out ek_frame_dt (off by default). A display shows frames at even times but the program is woken a little early
// or late, so measured times jitter by a millisecond or two; on, a time near a whole number of refreshes counts as
// that many, and what it was off by is paid back slowly, so game time doesn't drift. For motion that must look steady
// at a fixed refresh rate with vsync. Leave it off with a variable refresh rate or without vsync, where frames really
// are uneven: there it adds jitter. Replays keep the recording's times either way.
void ek_frame_set_smoothing(ek_t *e, bool on);

// A fixed timestep, for simulations that must not depend on the frame rate.
// Keep the clock in game state; each frame it says how many steps of 1/hz
// to run, and alpha (0..1) how far the frame is into the next step, for
// drawing between the last two states:
//
//   for (u32 n = ek_fixed_steps(e, &s->clock, 60.0f); n; n--) simulate(s, s->clock.step);
//   draw(s, s->clock.alpha);
//
// After a long stall it runs at most 8 steps and drops the rest, so a slow
// machine slows the game down instead of spiralling.
typedef struct {
  f64 accumulator; // seconds not simulated yet
  f32 step;        // seconds per step: 1/hz
  f32 alpha;
} ek_fixed_clock_t;

u32 ek_fixed_steps(ek_t *e, ek_fixed_clock_t *clock, f32 hz);

// The machine, outside game time: a replay sees today's values, so games
// show them (a clock, a debug overlay, a crash report) rather than simulate
// with them. ek_platform.h has the structs.
//
// The local date and time (ek_date_t: year, month, day, weekday, hour...,
// utc_offset, unix_ms). Zeros where the platform can't tell. Any lane.
ek_date_t ek_date_now(ek_t *e);
// A snapshot of the machine (ek_system_t): host, OS, cores, uptime, memory
// and swap, CPU times (total and per core: usage is the busy share of the
// change between two snapshots), this process's memory and CPU time. Linux
// and Windows; elsewhere false, with only cores set. A few small reads: a
// few times a second, not every frame of a busy game. Any lane.
bool ek_system(ek_t *e, ek_system_t *out);

// The engine's numbers for the last finished frame (zeros before one has).
typedef struct {
  f32 game_ms;    // ek_game_frame on lane 0, without ek_draw_begin's wait for a frame slot
  f32 ui_ms;      // the UI's layout and recording at ek_draw_end (part of game_ms)
  u32 ui_boxes;   // boxes the UI drew
  u64 sprites;    // 2D draws: sprites, shapes, glyphs
  u32 batches;    // 2D draw calls
  u64 meshes;     // 3D mesh draws recorded, and drawn after culling
  u64 meshes_drawn;
  u32 draws3d;    // 3D draw calls, shadow passes included
  u64 splats;     // splats drawn (ek_draw_splats)
  f32 render_ms;  // the renderer after the game: placing, sorting, recording, submitting (no waits)
  f32 prepare3d_ms; // part of it: sorting 3D draws into instanced runs (wide past 8192 meshes)
  f32 acquire_ms; // waiting for the window's next image
  f32 ran_ms;     // how long lane 0 ran on a core during the frame; the rest it waited (0: unknown)
  u32 lanes;
  f32 gpu_ms;     // the GPU's time in a recent frame's passes and compute (two or three frames back); 0 where it can't be timed
  f32 scale3d;    // the last 3D scene's render scale this frame (dynamic resolution moves it; 0 without 3D)
} ek_stats_t;
ek_stats_t ek_stats(ek_t *e);

// A generator the engine keeps, for games that don't want their own:
// seeded from EK_SEED (0 when unset), so runs and replays repeat. Lane 0
// only; wide code uses ek_hash_rand (base/ek_random.h).
ek_rng_t *ek_rng(ek_t *e);
s32       ek_random(ek_t *e, s32 lo, s32 hi); // [lo, hi] from ek_rng

// The window's close button (or the OS asking to quit) stops the game after
// the frame it arrives in. A game that wants a say ("save first?") calls this
// every frame: calling it takes the request over for that frame, and the
// game calls ek_quit when it is ready.
bool ek_quit_requested(ek_t *e);

// Units. Draws and the mouse use the default target's pixels: the canvas's
// when there is one, the window's otherwise (ek_mouse_screen and a .screen
// view use the window's). Window and desktop requests (sizes, positions,
// limits, monitors) use logical units like ek_window_config_t: pixels
// divided by the window's content scale (ek_window(e).scale). What the window
// reports about itself (ek_window, ek_screen_width) is pixels.

// The window's client area in pixels (during a replay: the recorded one).
u32 ek_screen_width(ek_t *e);
u32 ek_screen_height(ek_t *e);

// Where drawing goes by default: the canvas's size, or the window's.
u32 ek_canvas_width(ek_t *e);
u32 ek_canvas_height(ek_t *e);
// Changes the canvas by the same rules as ek_window_config_t (0, 0,
// EK_CANVAS_DEFAULT: none), keeping the bars' colour. Lane 0, outside ek_draw_begin/end.
void ek_canvas_set(ek_t *e, u32 width, u32 height, ek_canvas_scale_t scale);
// The letterbox bars' colour (alpha 0: black). Lane 0.
void ek_canvas_bars(ek_t *e, ek_color_t color);

// The window. Size, scale, focus and resized come from the input snapshot (a
// replay shows the recorded ones); the rest is the window as it is now.
typedef struct {
  u32 width, height; // pixels
  f32 scale;         // content scale: 1 at 96 DPI; size UI and text by it
  bool resized;      // the size changed this frame
  bool focused;
  bool mouse_inside;
  bool minimized;
  bool maximized;
  bool fullscreen;   // borderless, covering the monitor
} ek_window_t;

ek_window_t ek_window(ek_t *e);
// Requests to the window manager: the outcome shows in ek_window later, if
// it agrees. Lane 0 only.
void ek_window_set_title(ek_t *e, const char *title);
void ek_window_set_size(ek_t *e, u32 width, u32 height); // logical units
void ek_window_set_size_limits(ek_t *e, u32 min_width, u32 min_height, u32 max_width, u32 max_height); // logical; 0: none
void ek_window_set_fullscreen(ek_t *e, bool fullscreen);
void ek_window_maximize(ek_t *e);
void ek_window_minimize(ek_t *e);
void ek_window_restore(ek_t *e);
void ek_window_set_present(ek_t *e, ek_present_t present);
// Where the window's client area is on the desktop, logical units; (0, 0)
// where the window system won't say (the web, Wayland).
ek_vec2_t ek_window_position(ek_t *e);
void ek_window_set_position(ek_t *e, s32 x, s32 y);
// The window's icon: rows of RGBA (straight alpha), top row first; NULL: the
// default. 64x64 or larger; the OS scales it. The web sets the page's icon.
void ek_window_set_icon(ek_t *e, const void *rgba, u32 width, u32 height);
void ek_window_set_opacity(ek_t *e, f32 opacity); // 0..1; X11 needs a compositor
void ek_window_focus(ek_t *e);                    // to the front, if the window manager agrees
// Floating tools, widgets and overlays (an undecorated, transparent window):
// the window manager moves the window with the mouse until the left button
// comes up. Call it in the frame the button went down on what drags the
// window (a title bar of your own, a panel's background). False where the
// window system can't (the web, replays). On Windows frames pause while it moves.
bool ek_window_drag(ek_t *e);
// Where the window takes the mouse, in draw coordinates: everywhere else,
// clicks, the wheel and the pointer go to the windows under it (the desktop,
// through a transparent window). NULL or 0 rects: the whole window (the
// default); up to 16. Set it again when what is drawn moves (the same rects
// again cost nothing). False where the window system can't: Wayland and X11
// (with XFixes) can; Windows and the web not yet.
bool ek_window_set_input_region(ek_t *e, const ek_rect_t *rects, u32 count);

// Monitors (ek_platform.h's ek_monitor_t: name, desktop rect, work area,
// scale, refresh rate, primary). Rects are logical units, like window
// positions, so they add up with them (one divisor: the window's scale; a
// monitor's own pixels are its width times the ratio of the two scales).
// The list is read when the window opens and again when ek_monitors_changed
// says it changed; any lane may read it.
u32          ek_monitor_count(ek_t *e);
ek_monitor_t ek_monitor(ek_t *e, u32 index);
bool         ek_monitors_changed(ek_t *e); // this frame: plugged, unplugged, rearranged
u32          ek_window_monitor(ek_t *e);   // the one holding most of the window. Lane 0.

// Waiting for input: with a timeout above 0,
// each frame first sleeps until input arrives or that many seconds pass.
// Tools and editors that only change on input then use no CPU while idle.
// Desktop only (the browser drives the web's frames); replays don't wait.
void ek_frame_wait_events(ek_t *e, f32 timeout_seconds);

// Opens a link in the default browser (or mail program): http, https and
// mailto only. False when refused or when nothing could open it. Lane 0.
bool ek_open_url(ek_t *e, const char *url);

// The command line after the program name (none on the web), and environment
// variables (on the web, the page's URL query: ?NAME=value). Empty past the
// end or when unset; the strings last as long as the program. For tools and
// editors (a file to open, a script to run): read them at start, not every
// frame (on the web each ek_env call copies). ek_env: lane 0.
u32      ek_arg_count(ek_t *e);
sp_str_t ek_arg(ek_t *e, u32 index);
sp_str_t ek_env(ek_t *e, const char *name);

// Saves this frame as a PNG once it has rendered (desktop; logs where it
// can't). path is relative to the working directory. Lane 0 only. Automated
// runs can ask with EK_SCREENSHOT=frame:path instead (api/ek_automation.c).
void ek_screenshot(ek_t *e, const char *path);

// Video capture (desktop): every frame from here, with its sound, into a
// movie when it stops (or the program ends). .mp4: H.264 and AAC-LC sound
// (faststart: plays in browsers, Discord, phones, VLC, mpv, QuickTime);
// .mov: H.264 and uncompressed PCM sound; .y4m: raw frames. The size is the
// first frame's (or EK_CAPTURE_SIZE=WxH in headless mode).
//   - Offline (EK_CAPTURE / EK_REPLAY): frame-exact synchronous capture + offline mix.
//   - Live (ek_capture_start while playing): async 4-slot GPU readback ring,
//     wide YUV conversion on lanes, dedicated encoder thread, and live audio tap
//     from the mixer, with variable frame timing so the game stays smooth.
// Lane 0.
typedef struct {
  u32 quality;   // 1..100 (H.264's quantizer from 51 down to 10); 0: 70
  u32 speed;     // 1 (slowest, smallest) .. 10; 0: 5
  bool no_audio;
} ek_capture_t;

typedef struct {
  u64 frames;        // video frames encoded so far
  u64 dropped;       // live frames skipped when the encoder ring was full (dt carried forward)
  u64 audio_frames;  // stereo PCM frames captured so far
  f64 seconds;       // movie duration encoded so far
  u32 width, height;
  bool live;         // true: async live mode (readback ring + encoder thread)
  bool hw_encode;    // true: GPU hardware H.264 encoder active (Vulkan Video)
  bool active;
} ek_capture_stats_t;

bool               ek_capture_start(ek_t *e, const char *path, const ek_capture_t *opts);
void               ek_capture_stop(ek_t *e);
bool               ek_capturing(ek_t *e);
ek_capture_stats_t ek_capture_stats(ek_t *e);

// Input: a snapshot of this frame, taken before ek_game_frame, the same on
// every lane. "Pressed" and "released" mean during this frame, and a tap that
// starts and ends inside one frame still reads as pressed (and released).
// Keys are physical positions named after the US layout (ek_platform.h).
bool ek_key_down(ek_t *e, ek_key_t key);
bool ek_key_pressed(ek_t *e, ek_key_t key);
bool ek_key_released(ek_t *e, ek_key_t key);
bool ek_key_repeated(ek_t *e, ek_key_t key); // pressed or auto-repeated: menus, text cursors
u32  ek_key_presses(ek_t *e, ek_key_t key);  // 2 for a double tap inside one frame
u32  ek_mods(ek_t *e);                        // EK_MOD_* held at the end of the frame

// What was typed this frame, UTF-8, after the keyboard layout and IME. Use
// it for text fields; use keys for controls. Text input is on from the start;
// ek_text_input_stop turns it off where nothing takes text (keys then skip
// the input method: no IME latency; phones keep their keyboards down), and
// ek_text_input_start turns it on, with the field's rect (in draw
// coordinates, like the mouse) for the IME's candidate window. Lane 0.
sp_str_t ek_text_input(ek_t *e);
void ek_text_input_start(ek_t *e, ek_rect_t field);
void ek_text_input_stop(ek_t *e);
bool ek_text_input_active(ek_t *e);
// The system clipboard's text, copied into arena (empty when it holds none), and setting it. Lane 0. A replay
// has its own, empty at first: what the program copies pastes back, what came from elsewhere when it was recorded
// doesn't (the UI's text fields go through the same calls).
sp_str_t ek_clipboard_get(ek_t *e, ek_arena_t *arena);
void     ek_clipboard_set(ek_t *e, sp_str_t text);
// What a key types in the current layout, for prompts ("press Z to jump"
// shows "W" on AZERTY): upper-cased, or the key's name ("Space", "F1") for
// keys that type nothing. Lane 0; the string lives until the next call for
// that key.
const char *ek_key_label(ek_t *e, ek_key_t key);

// Files dropped on the window this frame: their paths (desktop) or names (the
// web, which never shows paths), where they landed (draw coordinates, like
// the mouse), and their
// bytes (in arena; the web hands over what the browser gave the page). Files of any size can
// be dropped: check ek_dropped_size (0: unknown) first. Web pages don't read files over 256 MB.
u32       ek_dropped_count(ek_t *e);
sp_str_t  ek_dropped_path(ek_t *e, u32 index);
ek_vec2_t ek_dropped_pos(ek_t *e, u32 index);
u64       ek_dropped_size(ek_t *e, u32 index);
bool      ek_dropped_read(ek_t *e, u32 index, ek_arena_t *arena, sp_mem_slice_t *out);

// ---------------------------------------------------------------------------
// Files. A game sees three places, never the working directory by accident:
// packaged data (read-only: data/ next to the executable, preloaded on the
// web), saves (the user's data directory, IndexedDB on the web) and, on
// desktop only, the whole file system (ek_fs_*, for mods and editors).
// Paths take '/' everywhere; ek_path_* (ek_path.h) splits and joins them.

// Packaged data, read now into arena. Any lane on desktop; lane 0 on the web.
ek_err_t ek_data_read(ek_t *e, ek_arena_t *arena, const char *path, sp_mem_slice_t *out);

// Requests: saves and packaged data, read and written off the frame (an IO
// thread on desktop, IndexedDB on the web) in the order asked, and polled.
// Lane 0. Up to 64 run at once (EK_IO_SLOTS); each holds its result until
// it is taken or freed.
//
//   ek_request_t r = ek_save_write(e, "slot1", &progress, sizeof(progress));
//   ek_request_free(e, r);   // fire and forget: the write still lands
//   ...
//   state->load = ek_save_read(e, "slot1");
//   if (ek_request_status(e, state->load) == EK_REQUEST_DONE) ek_request_take(e, state->load, arena, &bytes);
//
// Save names are plain file names (ek_path_is_portable_name: no folders, no
// leading dot); writes replace the old save atomically, so a crash or power
// cut leaves the old save or the new one. Shutdown waits for writes in
// flight; on the web, closing the tab mid-write keeps the old save.
//
// A request that can't start (a bad name, every slot busy) returns the null
// request: its status is FAILED and its error says why. Replays read the
// saves on disk, so a game whose saves differ from the recording's replays
// differently.
typedef struct { u32 v; } ek_request_t;

typedef enum {
  EK_REQUEST_NONE = 0, // freed, taken, or never made
  EK_REQUEST_PENDING,
  EK_REQUEST_DONE,
  EK_REQUEST_FAILED,   // ek_request_error says why
} ek_request_status_t;

// Whose saves: the user directory is <org>/<app> under the OS's data folder
// ($XDG_DATA_HOME, %APPDATA%). Call before the first save request (after it,
// a warning and nothing changes); unset, the game is the executable's name.
// EK_SAVE_DIR=path overrides it (tests).
void         ek_save_set_app(ek_t *e, const char *org, const char *app);
ek_request_t ek_save_write(ek_t *e, const char *name, const void *data, u64 size); // copies data now
ek_request_t ek_save_read(ek_t *e, const char *name);   // EK_ERR_NOT_FOUND: no such save
// The same for a struct described with EK_REFLECT (base/ek_reflect.h): newer builds read the save whatever fields came,
// went, moved or changed size since. version is yours, for changes of meaning. Taking it leaves value alone unless it
// gives EK_OK, and keeps the fields the save hasn't got (so set the defaults first). version may be NULL there.
ek_request_t ek_save_write_value(ek_t *e, const char *name, const ek_type_t *type, const void *value, u32 version);
ek_err_t     ek_request_take_value(ek_t *e, ek_request_t r, const ek_type_t *type, void *value, u32 *version);
ek_request_t ek_save_delete(ek_t *e, const char *name);
ek_request_t ek_save_list(ek_t *e);                      // take it with ek_request_take_list
ek_request_t ek_data_request(ek_t *e, const char *path); // packaged data, like ek_data_read

ek_request_status_t ek_request_status(ek_t *e, ek_request_t r);
ek_err_t            ek_request_error(ek_t *e, ek_request_t r); // EK_OK unless FAILED
// A finished request's bytes, copied into arena; the request is freed. EK_ERR_BUSY while pending.
ek_err_t ek_request_take(ek_t *e, ek_request_t r, ek_arena_t *arena, sp_mem_slice_t *out);
// A finished ek_save_list: name, size and time (seconds) of each save, oldest first, then by name, copied into arena.
ek_err_t ek_request_take_list(ek_t *e, ek_request_t r, ek_arena_t *arena, ek_file_info_t **out, u32 *count);
// Gives the request back. A pending one still runs (a write still lands); its result is dropped.
void     ek_request_free(ek_t *e, ek_request_t r);

// The file system, synchronously: desktop only (ek_fs_available; elsewhere
// every call returns EK_ERR_UNSUPPORTED), any lane. Paths are the OS's,
// relative ones from the working directory. For mods, level editors and
// tools; games keep their own files in saves, which work everywhere.
bool     ek_fs_available(ek_t *e);
ek_err_t ek_fs_read(ek_t *e, ek_arena_t *arena, const char *path, sp_mem_slice_t *out);
ek_err_t ek_fs_write(ek_t *e, const char *path, const void *data, u64 size); // atomic replace
ek_err_t ek_fs_delete(ek_t *e, const char *path);                          // a file or an empty directory
ek_err_t ek_fs_rename(ek_t *e, const char *from, const char *to);          // replaces a file at to
ek_err_t ek_fs_copy(ek_t *e, const char *from, const char *to);            // atomic replace at to
ek_err_t ek_fs_make_dir(ek_t *e, const char *path);                        // and its parents
ek_err_t ek_fs_info(ek_t *e, const char *path, ek_file_info_t *out);       // EK_ERR_NOT_FOUND: nothing there
ek_err_t ek_fs_list(ek_t *e, ek_arena_t *arena, const char *dir, ek_file_info_t **out, u32 *count);
ek_err_t ek_fs_working_dir(ek_t *e, ek_arena_t *arena, sp_str_t *out);
// The user's folders (EK_DIR_HOME, _DESKTOP, _DOCUMENTS, _DOWNLOADS, _MUSIC, _PICTURES, _VIDEOS): where the
// desktop keeps them (XDG user directories, Windows' known folders). Not created: ek_fs_make_dir before writing.
ek_err_t ek_fs_known_dir(ek_t *e, ek_arena_t *arena, ek_known_dir_t dir, sp_str_t *out);
// Opens a local file or folder in the OS's default program (desktop only). Lane 0.
bool     ek_fs_open(ek_t *e, const char *path);
// Opens a desktop terminal emulator in the given directory (desktop only). Lane 0.
bool     ek_fs_open_terminal(ek_t *e, const char *dir);
// Moves a file or directory to the OS trash (XDG Trash on Linux, Recycle Bin on Windows).
ek_err_t ek_fs_trash(ek_t *e, const char *path);
// Mounted user volumes with mount path, label, total and available bytes.
ek_err_t ek_fs_volumes(ek_t *e, ek_arena_t *arena, ek_volume_info_t **out, u32 *count);

// Networking (desktop: Linux and Windows; ek_net_supported is false on the web): connections between copies of a
// game, carrying whole messages (1 to EK_NET_MESSAGE_MAX bytes) in order, over TCP. One copy hosts, the others join
// with its code (ek_net_code_t: its addresses, port and a secret; ek_net_code_write and ek_net_code_read turn it
// into text a player pastes, ek/net/ek_net.h). The host lets in only those who hold the secret. Lane 0; nothing
// blocks, the engine does the socket work once a frame and in these calls. Sample 30_network.
typedef struct { u32 v; } ek_connection_h;
typedef enum {
  EK_CONNECTION_NONE,       // the null handle, or one that was closed
  EK_CONNECTION_CONNECTING, // joining: reaching the host, then showing it the secret
  EK_CONNECTION_OPEN,
  EK_CONNECTION_CLOSED,     // the other end left, the host turned us away, or the network broke: close the handle
} ek_connection_state_t;
bool ek_net_supported(ek_t *e);
// Listens on port (0: one the system picks) on every address of this machine, with a new secret (from the OS's
// secure generator); returns the port, 0 when it can't.
u16  ek_net_host(ek_t *e, u16 port);
void ek_net_host_stop(ek_t *e); // connections already made stay open
// The code that leads others here: this machine's network addresses (home network first), the port, the secret.
ek_net_code_t ek_net_host_code(ek_t *e);
// The next player let in, or the null handle.
ek_connection_h ek_net_accept(ek_t *e);
// Starts joining: every address in the code at once, the first to answer wins.
ek_connection_h ek_net_join(ek_t *e, const ek_net_code_t *code);
ek_connection_state_t ek_net_state(ek_t *e, ek_connection_h c);
// Queues a message (copied); false when the connection isn't open or its queue (64 KB) is full.
bool ek_net_send(ek_t *e, ek_connection_h c, const void *msg, u32 len);
// The next whole message into out: its length, 0 when none has come. A message over cap closes the connection.
u32  ek_net_receive(ek_t *e, ek_connection_h c, void *out, u32 cap);
ek_net_addr_t ek_net_peer(ek_t *e, ek_connection_h c);
// What this build speaks (ek_type_hash of its messages' types, a version number): a joiner with another one is turned
// away. Both ends set it before hosting or joining; the default is 0.
void ek_net_set_protocol(ek_t *e, u64 protocol);
bool ek_net_wrong_protocol(ek_t *e, ek_connection_h c); // why a join ended CLOSED: the host is another version
// Structs described with EK_REFLECT as messages: a byte (kind, yours) and the value packed (ek_reflect_pack).
// sent NULL sends all of it. Otherwise sent is this connection's copy of what the other end has (zero at first): only
// what changed goes, nothing when nothing did, and sent becomes value. False when the queue is full or it is too long.
// The other end reads it with ek_net_read_value into a value it keeps (zero at first, or zeroed for whole ones).
bool ek_net_send_value(ek_t *e, ek_connection_h c, u8 kind, const ek_type_t *type, const void *value, void *sent);
bool ek_net_read_value(const void *msg, u32 len, const ek_type_t *type, void *value); // false: not such a message
void ek_net_close(ek_t *e, ek_connection_h c); // also frees the handle; what's queued goes if the socket takes it now

bool      ek_mouse_down(ek_t *e, ek_mouse_button_t button);
bool      ek_mouse_pressed(ek_t *e, ek_mouse_button_t button);
bool      ek_mouse_released(ek_t *e, ek_mouse_button_t button);
// Where draws go: canvas pixels when there is a canvas (outside 0..size over
// the bars), window pixels otherwise. ek_mouse_screen: always window pixels
// (for .screen views). Delta is in the same units as ek_mouse_pos, except
// in relative mode: raw device motion, unscaled.
ek_vec2_t ek_mouse_pos(ek_t *e);
ek_vec2_t ek_mouse_screen(ek_t *e);
ek_vec2_t ek_mouse_delta(ek_t *e);
ek_vec2_t ek_mouse_wheel(ek_t *e); // notches this frame: +y away from the user, +x right

// Gamepads, in slots 0 to EK_PAD_SLOTS-1 (ek_platform.h has the buttons and
// axes). A pad keeps its slot while connected and gets it back when it
// reconnects. EK_PAD_ANY as the slot means "any connected pad" for buttons
// (and the first moved stick for sticks): single-player games need no slots.
#define EK_PAD_ANY 0xFFFFFFFFu

typedef enum { EK_PAD_STICK_LEFT, EK_PAD_STICK_RIGHT } ek_pad_stick_t;

bool          ek_pad_connected(ek_t *e, u32 slot);
ek_pad_kind_t ek_pad_kind(ek_t *e, u32 slot);
const char   *ek_pad_name(ek_t *e, u32 slot); // "DualSense Wireless Controller"; "" when empty. Lane 0
bool          ek_pad_down(ek_t *e, u32 slot, ek_pad_button_t button);
bool          ek_pad_pressed(ek_t *e, u32 slot, ek_pad_button_t button);
bool          ek_pad_released(ek_t *e, u32 slot, ek_pad_button_t button);
f32           ek_pad_axis(ek_t *e, u32 slot, ek_pad_axis_t axis); // raw (see EK_PAD_AXES)
// A stick with a radial deadzone: 0 inside 15% of travel, then rescaled so it
// still reaches 1. +y down.
ek_vec2_t     ek_pad_stick(ek_t *e, u32 slot, ek_pad_stick_t stick);
// Rumble: low drives the big (heavy) motor, high the small (buzzy) one, 0..1,
// for seconds of game time (0: until the next call). Light: the pad's colour
// light, where it has one. Lane 0 only; replays send nothing.
void          ek_pad_rumble(ek_t *e, u32 slot, f32 low, f32 high, f32 seconds);
void          ek_pad_light(ek_t *e, u32 slot, ek_color_t color);

// The whole snapshot, and the frame's events in order (for UI, text editing,
// and anything that cares about order within a frame). Both stay valid until
// the next frame.
const ek_input_t *ek_input(ek_t *e);
ek_events_t       ek_events(ek_t *e);

// Actions (input/ek_action.h): keys, buttons and sticks bound to what the player means. Update a map once a frame,
// before asking it. A binding's name for prompts and settings screens, in the player's keyboard layout and pad
// ("Space", "Cross", "Left mouse"), in arena; lane 0.
void     ek_actions_update(ek_t *e, ek_actions_t *map);
sp_str_t ek_bind_label(ek_t *e, ek_arena_t *arena, ek_bind_t bind);

// Cursor. Relative mode hides the cursor and keeps it in the window while it
// is focused; ek_mouse_delta then reports unaccelerated motion (mouse look).
// Lane 0 only (from ek_game_frame).
void ek_cursor_set(ek_t *e, ek_cursor_t cursor);
void ek_cursor_show(ek_t *e, bool visible);
void ek_mouse_set_relative(ek_t *e, bool relative);

// ---------------------------------------------------------------------------
// Audio. Sounds play on voices, voices on buses, buses into the master. A
// mixer on its own thread does the work: these calls queue commands, and a
// frame's commands reach it together when ek_game_frame returns, so sounds
// started in one frame start together. What they report (playing, time,
// the clock) is as of the frame's start. Lane 0. The device opens on the
// first audio call (EK_AUDIO=pipewire|alsa|wasapi|null picks one; headless
// runs use null; EK_AUDIO_DUMP=path.wav mixes offline, frame by frame, into
// a file: the same file on every run of a replay; .mp3 and .qoa too).
//
// Formats: WAV, QOA, Ogg Vorbis and MP3. Loading decodes the whole sound into
// memory, spread over every lane; streamed sounds (.stream) keep the file
// and decode as they play, for music: they load at once and use little
// memory, and up to EK_MIXER_DECODERS of them play at a time.
typedef struct { u32 v; } ek_sound_t;
typedef struct { u32 v; } ek_voice_t;
typedef struct { u32 v; } ek_bus_t;    // 0: the master bus
typedef struct { u32 v; } ek_stream_t;

typedef struct {
  bool stream; // decode while playing
} ek_sound_desc_t;

typedef struct {
  u64 frames;
  u32 rate;
  u32 channels;
  f32 seconds;
  bool streamed;
} ek_sound_info_t;

// From packaged data. 0 (and a log) when it can't.
ek_sound_t      ek_sound_load(ek_t *e, const char *path);
ek_sound_t      ek_sound_load_pro(ek_t *e, const char *path, const ek_sound_desc_t *desc);
// A WAV, QOA, Ogg Vorbis or MP3 file already in memory (copied).
ek_sound_t      ek_sound_load_memory(ek_t *e, const void *data, u64 size, const ek_sound_desc_t *desc);
// Samples made by the program: count frames of channels (1 or 2) interleaved floats, -1..1 (copied).
ek_sound_t      ek_sound_create(ek_t *e, const f32 *frames, u64 count, u32 channels, u32 rate);
// Voices playing it stop at once; its memory comes back a period later.
void            ek_sound_unload(ek_t *e, ek_sound_t sound);
ek_sound_info_t ek_sound_info(ek_t *e, ek_sound_t sound);

// The other way: a file's bytes, in arena, to save (ek_save_write, ek_fs_write). Empty (and a log) when it can't.
// how: WAV, QOA, or MP3 with its rate (ek_audio_encode_t in audio/ek_audio.h); NULL: WAV.
sp_mem_slice_t  ek_sound_encode(ek_t *e, ek_arena_t *arena, ek_sound_t sound, const ek_audio_encode_t *how);
// The same from samples made by the program: count frames of channels (1 or 2) interleaved floats.
sp_mem_slice_t  ek_audio_encode(ek_t *e, ek_arena_t *arena, const f32 *frames, u64 count, u32 channels, u32 rate,
                                const ek_audio_encode_t *how);

// How a voice plays. Zeroed fields are the defaults.
typedef struct {
  f32 volume;          // 0: 1 (start silent with fade_in)
  f32 pan;             // -1 left, 0 centre, 1 right
  f32 pitch;           // 0: 1; 2 plays an octave up, twice as fast
  bool loop;
  bool paused;         // starts paused: ek_voice_resume
  ek_bus_t bus;        // 0: the master
  f32 start;           // seconds into the sound
  f32 fade_in;         // seconds
  f32 loop_start;      // seconds; with loop_end 0 the loop runs to the end
  f32 loop_end;
  u64 at;              // the ek_audio_clock frame to start on, exactly; 0 (or past): as soon as it can
  s32 priority;        // when too many play, this one may stop one whose priority isn't higher (the lowest, then
                       // the oldest; it fades out over a few milliseconds)
  const ek_spatial_t *spatial; // where it is in the world (copied); NULL: nowhere, heard as it is
} ek_play_t;

// A voice, or 0 (and a log) when too many play and all of them matter more.
// Fire and forget is fine: a voice that ends gives its slot back.
ek_voice_t ek_sound_play(ek_t *e, ek_sound_t sound);
ek_voice_t ek_sound_play_pro(ek_t *e, ek_sound_t sound, const ek_play_t *play);

// Positional sound (ek_listener_t, ek_spatial_t in audio/ek_audio.h): volume, pan and pitch from where the voice and
// the listener are, on top of the voice's own. Set the listener every frame it moves (the camera or the player);
// voices follow it. ek_sound_play_at: metres, heard to 50 of them; ek_play_t.spatial says more (2D games: distances
// in pixels). Moving voices: ek_voice_set_spatial each frame.
void       ek_listener_set(ek_t *e, const ek_listener_t *listener);
ek_voice_t ek_sound_play_at(ek_t *e, ek_sound_t sound, ek_vec3_t position);
void       ek_voice_set_spatial(ek_t *e, ek_voice_t voice, const ek_spatial_t *spatial);

// Voices. Calls on a voice that has ended do nothing. Changes ramp over a
// few milliseconds, so none of them clicks.
void ek_voice_stop(ek_t *e, ek_voice_t voice);
void ek_voice_pause(ek_t *e, ek_voice_t voice);
void ek_voice_resume(ek_t *e, ek_voice_t voice);
void ek_voice_set_volume(ek_t *e, ek_voice_t voice, f32 volume);
void ek_voice_fade(ek_t *e, ek_voice_t voice, f32 volume, f32 seconds); // to volume over seconds
void ek_voice_fade_out(ek_t *e, ek_voice_t voice, f32 seconds);        // to silence, then stops
void ek_voice_set_pan(ek_t *e, ek_voice_t voice, f32 pan);
void ek_voice_set_pitch(ek_t *e, ek_voice_t voice, f32 pitch);
void ek_voice_set_loop(ek_t *e, ek_voice_t voice, bool loop);
void ek_voice_seek(ek_t *e, ek_voice_t voice, f32 seconds);
bool ek_voice_playing(ek_t *e, ek_voice_t voice); // hasn't ended and isn't paused
bool ek_voice_paused(ek_t *e, ek_voice_t voice);
f32  ek_voice_time(ek_t *e, ek_voice_t voice);    // seconds into its sound (loops wrap)

// Buses: groups of voices (music, effects, UI) with their own volume, mute,
// low-pass and effect. A bus feeds its parent (0: the master).
ek_bus_t ek_bus_create(ek_t *e, ek_bus_t parent);
void     ek_bus_destroy(ek_t *e, ek_bus_t bus); // its voices and child buses move to the master
void     ek_bus_set_volume(ek_t *e, ek_bus_t bus, f32 volume);
void     ek_bus_fade(ek_t *e, ek_bus_t bus, f32 volume, f32 seconds);
void     ek_bus_set_mute(ek_t *e, ek_bus_t bus, bool mute);
void     ek_bus_set_lowpass(ek_t *e, ek_bus_t bus, f32 hz); // 0: off (muffled under water, behind a door)
// fn processes the bus's frames in place on the audio thread: filters, delays, meters. NULL removes it. Bus 0 is the whole mix.
void     ek_bus_set_effect(ek_t *e, ek_bus_t bus, ek_audio_fn_t *fn, void *user);

// A chain of effects (audio/ek_dsp.h: equaliser, reverb, delay, ...) on a bus; NULL: none. The arena it is in has to
// outlive it there.
void     ek_bus_set_fx(ek_t *e, ek_bus_t bus, ek_fx_t *fx);

// The master volume (the master bus's).
void ek_audio_set_volume(ek_t *e, f32 volume);
f32  ek_audio_volume(ek_t *e);

// Making sound in code. A generator voice calls fn on the audio thread for
// every block (zeros in, stereo frames out at ek_audio_rate): synthesizers,
// procedural sound. It plays until stopped; share state with it through
// atomics or rings, never locks. play may be NULL.
ek_voice_t ek_audio_play_fn(ek_t *e, ek_audio_fn_t *fn, void *user, const ek_play_t *play);
// A synthesizer (audio/ek_dsp.h), as a generator. It starts a moment ahead, on a frame it knows: notes stamped with
// ek_audio_clock frames then land on them.
ek_voice_t ek_synth_play(ek_t *e, ek_synth_t *synth, const ek_play_t *play);
// A stream: a ring the game writes samples into each frame (emulators,
// sound made on the game's side); a voice plays it at its own rate and
// plays silence while it runs dry. frames: the ring's size (rounded up to a
// power of two); keep it a few frames' worth ahead.
ek_stream_t ek_stream_create(ek_t *e, u32 channels, u32 rate, u32 frames);
u32         ek_stream_space(ek_t *e, ek_stream_t stream); // frames ek_stream_write takes now
u32         ek_stream_write(ek_t *e, ek_stream_t stream, const f32 *frames, u32 count); // returns frames taken
ek_voice_t  ek_stream_play(ek_t *e, ek_stream_t stream, const ek_play_t *play);
void        ek_stream_destroy(ek_t *e, ek_stream_t stream);

// The device. The clock counts frames mixed since the device opened, as of
// this frame's start: schedule sample-exact starts (ek_play_t.at) from it,
// like a sequencer: at = ek_audio_clock(e) + latency + offset.
bool      ek_audio_ready(ek_t *e); // a device (maybe the null one) is running
u32       ek_audio_rate(ek_t *e);  // frames per second
u64       ek_audio_clock(ek_t *e);
ek_vec2_t ek_audio_peak(ek_t *e);  // the loudest sample, left and right, in the last mix

// The microphone: the default input (or one from ek_mic_devices), heard on a thread of its own at
// ek_audio_rate in 1 or 2 channels. What it hears waits in a ring of about 5
// seconds until ek_mic_read takes it: read every frame. Linux has PipeWire,
// then ALSA; elsewhere (and headless runs, EK_AUDIO=null, EK_AUDIO_DUMP) the
// null input, which hears silence: backend "null" means there is no
// microphone. Outside game time: a replay hears today's room. Lane 0.
typedef struct {
  bool open;
  const char *backend; // "pipewire", "alsa", "null"; "" when closed
  u32 rate, channels;
  u64 frames;          // read since the start
  u32 waiting;         // frames heard, not read yet
  u32 dropped;         // frames lost: the ring was full (reads came too late)
  f32 peak;            // the loudest sample of the latest period heard, 0..1
} ek_mic_info_t;
typedef struct {
  char id[128];    // what ek_mic_desc_t.device takes
  char name[128];  // for people: "Built-in Audio Analog Stereo"
  bool is_default; // the one ek_mic_start opens
} ek_mic_device_t;
typedef struct {
  u32 channels;       // 1 (mono) or 2 (0: 2)
  const char *device; // an id from ek_mic_devices; NULL or "": the default
} ek_mic_desc_t;
bool          ek_mic_start(ek_t *e, u32 channels); // 1 (mono) or 2; true once it runs (maybe the null input)
bool          ek_mic_start_pro(ek_t *e, const ek_mic_desc_t *desc);
void          ek_mic_stop(ek_t *e);
// The inputs there are, at most max (PipeWire; none where they can't be listed, or with the null input). Asks the
// sound server: milliseconds, so not every frame.
u32           ek_mic_devices(ek_t *e, ek_mic_device_t *out, u32 max);
// Takes up to max frames (max * channels floats, interleaved) in the order heard; returns how many.
u32           ek_mic_read(ek_t *e, f32 *frames, u32 max);
ek_mic_info_t ek_mic_info(ek_t *e);

// Textures: 2D images the GPU samples. Loading decodes PNG, JPEG, BMP, TGA,
// GIF (first frame), PSD, PIC or PNM from packaged data (data/ next to the
// executable). Colours are sRGB with straight alpha. They filter linearly
// and clamp at the edges until set otherwise. Lane 0, outside
// ek_draw_begin/end; a handle of 0 is "none" (and a log says why).
typedef struct { u32 v; } ek_texture_t;

typedef enum { EK_FILTER_LINEAR = 0, EK_FILTER_NEAREST } ek_filter_t;
typedef enum { EK_WRAP_CLAMP = 0, EK_WRAP_REPEAT, EK_WRAP_MIRROR } ek_wrap_t;

// How a texture is made (the _pro calls); zeroed: the plain calls' texture.
typedef struct {
  bool mipmaps;       // a mip chain (made at load, in linear light): smooth when drawn small, in 2D and 3D; a third more memory
  bool linear;        // data, not colour: normal and metal-rough maps (kept as they are: not sRGB, not premultiplied)
  ek_filter_t filter;
  ek_wrap_t wrap;     // EK_WRAP_REPEAT for textures that tile across a surface
} ek_texture_config_t;

// Pictures on the CPU (image/ek_image.h: make, edit, draw on, save), and into textures. The image is packaged data's,
// in arena; empty (and a log) when it can't be read.
ek_image_t   ek_image_load(ek_t *e, ek_arena_t *arena, const char *path);
ek_texture_t ek_texture_from_image(ek_t *e, ek_image_t image, const ek_texture_config_t *config); // config may be NULL

ek_texture_t ek_texture_load(ek_t *e, const char *path);
ek_texture_t ek_texture_load_pro(ek_t *e, const char *path, const ek_texture_config_t *config);
ek_texture_t ek_texture_create(ek_t *e, u32 width, u32 height, const void *rgba); // rgba may be NULL: transparent
ek_texture_t ek_texture_create_pro(ek_t *e, u32 width, u32 height, const void *rgba, const ek_texture_config_t *config);
bool         ek_texture_update(ek_t *e, ek_texture_t texture, const void *rgba);  // the whole texture; waits for the GPU
// Part of image (the whole texture's picture) into it: the rect that changed. Between ek_draw_begin and ek_draw_end it
// goes with the frame, without waiting (false, and nothing changed, when the frame's memory doesn't take it: up to
// 32 MB); outside, it waits for the GPU. A texture with mipmaps is written whole, and outside only.
bool         ek_texture_update_rect(ek_t *e, ek_texture_t texture, ek_image_t image, ek_image_rect_t rect);
void         ek_texture_set_filter(ek_t *e, ek_texture_t texture, ek_filter_t filter);
void         ek_texture_set_wrap(ek_t *e, ek_texture_t texture, ek_wrap_t wrap);
u32          ek_texture_width(ek_t *e, ek_texture_t texture);
u32          ek_texture_height(ek_t *e, ek_texture_t texture);
void         ek_texture_unload(ek_t *e, ek_texture_t texture);
// A texture views can draw into: pass it as
// ek_view_t.target, then draw it like any texture.
ek_texture_t ek_render_target_create(ek_t *e, u32 width, u32 height);

// A texture's pixels back from the GPU (a render target's as this frame leaves it; {0}: the window's). It takes a few
// frames: ask, poll, take. Lane 0. Up to 8 at once ({0} when none is free, or the texture has another format); taking
// or freeing one gives its slot back.
typedef struct { u32 v; } ek_readback_t;
ek_readback_t       ek_texture_read(ek_t *e, ek_texture_t texture);
ek_request_status_t ek_readback_status(ek_t *e, ek_readback_t r);
bool                ek_readback_take(ek_t *e, ek_readback_t r, ek_arena_t *arena, ek_image_t *out); // once DONE
void                ek_readback_free(ek_t *e, ek_readback_t r);
// A buffer's readback (ek_buffer_read): its bytes, once DONE.
bool                ek_readback_take_bytes(ek_t *e, ek_readback_t r, ek_arena_t *arena, sp_mem_slice_t *out);
// A file for the player to keep: a browser downloads it. False on the desktop (ek_fs_write where the player says).
bool                ek_offer_file(ek_t *e, const char *name, const void *data, u64 size);

// Drawing. Calls record, they don't draw: the engine renders the frame after
// ek_game_frame returns. Between begin and end, any lane may draw (from
// ek_lane_assist tasks, say). Draws land in the order the program issued
// them, whichever lane ran it (the same picture on any lane count), unless
// layer and depth say otherwise (below). Coordinates are pixels of the
// target (the canvas, or the window) from the top left, y down; colours are sRGB
// with straight alpha (ek_math.h has EK_WHITE and friends). The frame clears
// to black unless ek_clear says otherwise.
void ek_draw_begin(ek_t *e);
void ek_draw_end(ek_t *e);
void ek_clear(ek_t *e, ek_color_t color);
void ek_draw_rect(ek_t *e, ek_rect_t rect, ek_color_t color);
// Any convex quad, corners in order around it (either direction).
void ek_draw_quad(ek_t *e, ek_vec2_t a, ek_vec2_t b, ek_vec2_t c, ek_vec2_t d, ek_color_t color);
void ek_draw_pixel(ek_t *e, ek_vec2_t position, ek_color_t color); // a 1x1 rectangle at the target's pixel

// Shapes. Drawn from distances evaluated per pixel: exact edges at any size,
// zoom or rotation, antialiased unless ek_draw_antialias says otherwise (hard
// edges for pixel art). Each plain call has a _pro twin taking the same
// geometry and a style instead of the colour. Angles are degrees, clockwise
// on screen from the +x axis.
typedef enum {
  EK_GRADIENT_NONE = 0,
  EK_GRADIENT_LINEAR,  // color to color2 across the shape, along angle
  EK_GRADIENT_RADIAL,  // color at the centre to color2 at the edge
  EK_GRADIENT_CORNERS, // rects: color, color2, corner_colors[0], [1] at top left, top right, bottom right,
                       // bottom left; triangles: color, color2, corner_colors[0] at a, b, c
} ek_gradient_t;

typedef enum {
  EK_CAP_ROUND = 0,
  EK_CAP_BUTT,   // flat at the end point
  EK_CAP_SQUARE, // flat half a width past it
} ek_cap_t;

// Where polyline segments meet.
typedef enum {
  EK_JOIN_DEFAULT = 0, // miter on closed outlines (polygons, closed contours), round on open lines
  EK_JOIN_ROUND,
  EK_JOIN_MITER,       // sharp, bevelled past miter_limit
  EK_JOIN_BEVEL,       // cut flat
} ek_join_t;

// Zeroed fields are the defaults: a white, filled, solid shape.
typedef struct {
  ek_color_t color;            // all zero: white (with a texture: its tint), except in a gradient (transparent)
  f32 outline;                 // > 0: only an outline this many pixels wide (inside the edge; polygons, shapes: centred)
  f32 softness;                // pixels of blur at the edge: soft shadows and glows
  f32 radius;                  // rects: rounded corners
  f32 radii[4];                // rects: per corner (top left, top right, bottom right, bottom left), when any is set
  ek_gradient_t gradient;      // lines, polylines, polygons and shapes: linear and radial
  ek_color_t color2;           // the gradient's other end
  ek_color_t corner_colors[2]; // EK_GRADIENT_CORNERS (rects, triangles)
  f32 angle;                   // linear gradients: degrees (0: left to right, 90: top to bottom)
  f32 rotation;                // degrees, about origin (rects) or the centre (circles, ellipses, rings, n-gons)
  ek_vec2_t origin;            // rects: the point of the rect (from its top left) placed at rect.x, rect.y
  ek_cap_t cap;                // lines, polylines and splines: their ends (and their dashes')
  ek_join_t join;              // polylines, outlines of polygons and shapes
  f32 miter_limit;             // miters longer than this many half widths become bevels; 0: 4
  f32 dash, gap;               // lines: dash and gap lengths in pixels (0: solid); gap 0: as long as the dash
  f32 dash_offset;             // pixels the dashes start into their pattern (animate it: marching ants)
  bool even_odd;               // polygons and shapes: the even-odd fill rule (default: nonzero)
  ek_texture_t texture;        // a picture filling the shape (rounded images, avatars), times color; no gradient
  ek_rect_t src;               // its part, in texture pixels; zero: all of it
} ek_shape_style_t;

void ek_draw_rect_pro(ek_t *e, ek_rect_t rect, const ek_shape_style_t *style);
// Frosted glass: what's drawn under rect so far, blurred about radius pixels,
// inside the rect rounded by corner_radius (_pro: per corner, top left, top
// right, bottom right, bottom left); draws after it go over it (a translucent
// panel's background). Each one breaks the frame's pass and blurs its region
// at half size: keep them to a handful (the UI's floating panels).
void ek_draw_blur(ek_t *e, ek_rect_t rect, f32 radius, f32 corner_radius);
void ek_draw_blur_pro(ek_t *e, ek_rect_t rect, f32 radius, const f32 radii[4]);
void ek_draw_circle(ek_t *e, ek_vec2_t center, f32 radius, ek_color_t color);
void ek_draw_circle_pro(ek_t *e, ek_vec2_t center, f32 radius, const ek_shape_style_t *style);
void ek_draw_ellipse(ek_t *e, ek_vec2_t center, ek_vec2_t radii, ek_color_t color);
void ek_draw_ellipse_pro(ek_t *e, ek_vec2_t center, ek_vec2_t radii, const ek_shape_style_t *style);
// A ring between two radii, from start to end degrees: arcs, annuli, and
// pies (inner 0). end - start >= 360: whole.
void ek_draw_ring(ek_t *e, ek_vec2_t center, f32 inner, f32 outer, f32 start, f32 end, ek_color_t color);
void ek_draw_ring_pro(ek_t *e, ek_vec2_t center, f32 inner, f32 outer, f32 start, f32 end, const ek_shape_style_t *style);
void ek_draw_triangle(ek_t *e, ek_vec2_t a, ek_vec2_t b, ek_vec2_t c, ek_color_t color);
void ek_draw_triangle_pro(ek_t *e, ek_vec2_t a, ek_vec2_t b, ek_vec2_t c, const ek_shape_style_t *style);
// A regular polygon with a vertex straight below the centre (rotation turns it).
void ek_draw_ngon(ek_t *e, ek_vec2_t center, u32 sides, f32 radius, ek_color_t color);
void ek_draw_ngon_pro(ek_t *e, ek_vec2_t center, u32 sides, f32 radius, const ek_shape_style_t *style);
// Any polygon: concave or crossing itself (the nonzero rule), filled exactly
// (Slug's curve coverage, like text); outlines are closed polylines.
void ek_draw_polygon(ek_t *e, const ek_vec2_t *points, u32 count, ek_color_t color);
void ek_draw_polygon_pro(ek_t *e, const ek_vec2_t *points, u32 count, const ek_shape_style_t *style);

// Lines thick pixels wide. Polylines join round and cover every pixel once,
// so translucent ones stay even; closed ones join the last point to the first.
void ek_draw_line(ek_t *e, ek_vec2_t a, ek_vec2_t b, f32 thick, ek_color_t color);
void ek_draw_line_pro(ek_t *e, ek_vec2_t a, ek_vec2_t b, f32 thick, const ek_shape_style_t *style);
void ek_draw_arrow(ek_t *e, ek_vec2_t from, ek_vec2_t to, f32 thick, ek_color_t color); // a head at to
void ek_draw_lines(ek_t *e, const ek_vec2_t *points, u32 count, f32 thick, ek_color_t color);
void ek_draw_lines_pro(ek_t *e, const ek_vec2_t *points, u32 count, f32 thick, bool closed, const ek_shape_style_t *style);
// Splines through or near points (ek_spline_t in ek_math.h, which also
// evaluates them), flattened to a quarter pixel and drawn as a polyline.
void ek_draw_spline(ek_t *e, ek_spline_t kind, const ek_vec2_t *points, u32 count, f32 thick, ek_color_t color);
void ek_draw_spline_pro(ek_t *e, ek_spline_t kind, const ek_vec2_t *points, u32 count, f32 thick, const ek_shape_style_t *style);

// Shapes you build from lines, curves and arcs (vector/ek_vector.h:
// ek_shape_make, ek_shape_move, ek_shape_cubic, ek_shape_svg_path...),
// filled exactly like text (or outlined, centred on the contours, with
// style.outline). The shape's (0, 0) lands at position; pro scales it and
// turns it rotation degrees about style.origin (in the shape's units), and
// takes every style field (outlines stay style.outline pixels at any scale).
void ek_draw_shape(ek_t *e, const ek_shape_t *shape, ek_vec2_t position, ek_color_t color);
void ek_draw_shape_pro(ek_t *e, const ek_shape_t *shape, ek_vec2_t position, f32 scale, const ek_shape_style_t *style);

// SVG images (the subset vector/ek_vector.h lists: paths, basic shapes,
// groups, transforms, gradients, strokes; not text, filters or CSS): loaded
// once, their fills built into GPU memory for good, then drawn at any size
// for the cost of a few quads. Lane 0, outside ek_draw_begin/end.
typedef struct { u32 v; } ek_svg_t;

ek_svg_t  ek_svg_load(ek_t *e, const char *path);            // packaged data; 0 (and a log) on failure
ek_svg_t  ek_svg_load_memory(ek_t *e, sp_str_t text);
void      ek_svg_unload(ek_t *e, ek_svg_t svg);
ek_vec2_t ek_svg_size(ek_t *e, ek_svg_t svg);                // its width and height attributes (or viewBox)
// The parsed document (shapes and paints, viewBox units): hit tests, effects. NULL for a dead handle.
const ek_svg_doc_t *ek_svg_doc(ek_t *e, ek_svg_t svg);
// Fitted into dst, its aspect ratio kept, centred (SVG's default), times
// tint. pro: dst.x, dst.y place origin (a point in dst's own pixels) and it
// turns rotation degrees about it, like ek_draw_texture_pro.
void ek_draw_svg(ek_t *e, ek_svg_t svg, ek_rect_t dst, ek_color_t tint);
void ek_draw_svg_pro(ek_t *e, ek_svg_t svg, ek_rect_t dst, ek_vec2_t origin, f32 rotation, ek_color_t tint);

// Antialiasing for this lane's following shapes (on by default); returns the
// previous value. Off: hard edges, pixels in or out by their centres (a
// style's softness still blurs).
bool ek_draw_antialias(ek_t *e, bool on);

// Textures, tinted (EK_WHITE: as they are). src is in texture pixels; a
// negative width or height flips it. pro: dst.x and
// dst.y place origin (a point in dst's own pixels), and the texture turns
// rotation degrees about it.
void ek_draw_texture(ek_t *e, ek_texture_t texture, ek_vec2_t position, ek_color_t tint);
void ek_draw_texture_rect(ek_t *e, ek_texture_t texture, ek_rect_t src, ek_rect_t dst, ek_color_t tint);
void ek_draw_texture_pro(ek_t *e, ek_texture_t texture, ek_rect_t src, ek_rect_t dst, ek_vec2_t origin, f32 rotation,
                         ek_color_t tint);

// Sprite sheets, tilemaps, particles and trails (anim/ek_sprite_anim.h, tile/ek_tilemap.h, anim/ek_particles.h make
// and move them). Any lane.
//
// A cell of a sheet, its centre at position, scaled (0: 1; a negative width mirrors it).
void ek_draw_sprite(ek_t *e, ek_texture_t texture, const ek_sheet_t *sheet, u32 cell, ek_vec2_t position, ek_vec2_t scale,
                    f32 rotation, ek_color_t tint);
// The tiles inside view (world units: ek_camera2d_bounds), or all of them when it is zero.
void ek_draw_tilemap(ek_t *e, ek_texture_t texture, const ek_sheet_t *sheet, const ek_tilemap_t *map, ek_rect_t view, ek_color_t tint);
// Particles at x and y (z is ignored). texture 0: discs. sheet: for emitters with frames; else NULL. On lane 0 a big
// system draws on every lane.
void ek_draw_particles(ek_t *e, const ek_particles_t *p, const ek_emitter_t *how, ek_texture_t texture, const ek_sheet_t *sheet);
// The same as billboards, inside a 3D view; it needs a texture.
void ek_draw_particles_3d(ek_t *e, const ek_particles_t *p, const ek_emitter_t *how, ek_texture_t texture, const ek_sheet_t *sheet);
// A ribbon through the trail's points, width units wide at its head and none at its tail, color at the head to
// color_end at the tail. life: ek_trail_update's.
void ek_draw_trail(ek_t *e, const ek_trail_t *trail, f32 life, f32 width, ek_color_t color, ek_color_t color_end);
// A nine-patch: a picture whose corners keep their size while its edges and middle fill dst (panels, speech bubbles).
// margin: texture pixels from every side.
void ek_draw_nine_patch(ek_t *e, ek_texture_t texture, f32 margin, ek_rect_t dst, ek_color_t tint);
typedef struct {
  ek_rect_t src;                 // zero: the whole texture
  f32 left, top, right, bottom;  // texture pixels
  f32 scale;                     // of the borders; 0: 1. They shrink when dst is too small for them
  bool tile;                     // edges and middle repeat instead of stretching
  bool hollow;                   // no middle
} ek_nine_patch_t;
void ek_draw_nine_patch_pro(ek_t *e, ek_texture_t texture, const ek_nine_patch_t *patch, ek_rect_t dst, ek_color_t tint);

// Video playback (MPEG-1 video + MP2 audio .mpg via pl_mpeg, all platforms
// including the web). Decoded frames upload into an RGBA8 texture without GPU
// stalls and sync to the audio clock; ek_video_texture works with ek_ui_image,
// shapes and 3D materials as well as ek_draw_video. Lane 0 for load/control;
// ek_draw_video works from any lane.
typedef struct { u32 v; } ek_video_t;

typedef struct {
  u32 width, height;
  f32 fps;
  f32 duration;   // seconds (0 if unknown)
  f32 time;       // current playback position, seconds
  u32 audio_rate; // 0 if no audio track
  bool playing;
  bool paused;
  bool looping;
  bool ended;
  bool has_audio;
} ek_video_info_t;

ek_video_t      ek_video_load(ek_t *e, const char *path); // packaged data (.mpg); 0 (and a log) on failure
ek_video_t      ek_video_load_memory(ek_t *e, const void *data, u64 size);
void            ek_video_unload(ek_t *e, ek_video_t video);
void            ek_video_play(ek_t *e, ek_video_t video, bool loop);
void            ek_video_pause(ek_t *e, ek_video_t video);
void            ek_video_resume(ek_t *e, ek_video_t video);
void            ek_video_stop(ek_t *e, ek_video_t video);
void            ek_video_seek(ek_t *e, ek_video_t video, f32 seconds);
void            ek_video_set_volume(ek_t *e, ek_video_t video, f32 volume);
ek_video_info_t ek_video_info(ek_t *e, ek_video_t video);
ek_texture_t    ek_video_texture(ek_t *e, ek_video_t video);
void            ek_draw_video(ek_t *e, ek_video_t video, ek_rect_t dst, ek_color_t tint);

// Text. Strings are UTF-8, shaped (kerning, ligatures, Arabic, Indic, mixed
// directions) and drawn from any lane like other draws. The built-in fonts
// (Noto Sans, Bold, Mono from data/fonts/, and a pixel font) load with the
// window: ek_font_builtin works anywhere. ek_font_load reads a
// TrueType or OpenType file from packaged data. Fonts are trusted assets: don't
// load files from strangers. Font calls: lane 0, outside ek_draw_begin/end.
//
// size is the em in target pixels (CSS's font-size). Text is placed by the
// top left of its first line's box (ascent above the baseline).
typedef struct { u32 v; } ek_font_t;

typedef enum {
  EK_FONT_SANS = 0,
  EK_FONT_SANS_BOLD,
  EK_FONT_MONO,
  EK_FONT_PIXEL, // ek's own 5x7 pixel font, ASCII only (others draw '?'); sizes snap to multiples of 8 px
  EK_FONT_BUILTIN_COUNT,
} ek_font_builtin_t;

typedef enum {
  EK_ALIGN_START = 0, // left, or right for right-to-left paragraphs
  EK_ALIGN_END,
  EK_ALIGN_LEFT,
  EK_ALIGN_CENTER,
  EK_ALIGN_RIGHT,
} ek_align_t;

// How glyphs become pixels. AUTO: the atlas for unrotated text at the target's own scale up to 48 px, Slug otherwise.
typedef enum {
  EK_TEXT_AUTO = 0,
  EK_TEXT_ATLAS, // coverage rasterized at the exact size: the crispest small text
  EK_TEXT_SLUG,  // the glyph's curves evaluated per pixel: exact at any size, zoom or angle
  EK_TEXT_SDF,   // a distance field, scaled: soft corners when large; cheap per pixel
  EK_TEXT_MTSDF, // a multi-channel distance field: sharp corners when scaled; cheap per pixel
} ek_text_method_t;

// Zeroed fields are the defaults: the built-in sans at 16 px, white, aligned
// to the start, no wrapping.
typedef struct {
  ek_font_t font;      // 0: EK_FONT_SANS
  f32 size;            // 0: 16
  ek_color_t color;    // all zero: white
  ek_align_t align;    // within the wrap width (or the widest line)
  f32 wrap;            // pixels; 0: lines break only at newlines
  f32 line_spacing;    // times the font's line height; 0: 1
  f32 letter_spacing;  // pixels after every glyph
  ek_text_method_t method;
  f32 rotation;        // degrees, clockwise, about origin
  ek_vec2_t origin;    // pixels in the text's box; with a rotation, position is where it lands
  // Effects (AUTO picks MTSDF when any is set). Pixels at the text's size;
  // the field reaches about size / 5 past the outline, so keep them under that.
  f32 weight;               // fields: thicker (> 0) or thinner (< 0)
  f32 outline;              // fields: an outline this wide around the glyphs...
  ek_color_t outline_color; // ...in this colour
  f32 softness;             // fields: blurs the edges over this many target pixels
  ek_vec2_t shadow;         // a copy underneath, moved by this much (any method)...
  ek_color_t shadow_color;  // ...in this colour (alpha 0: no shadow)
  f32 shadow_softness;      // fields: the shadow's blur (a glow, with no offset)
  f32 contrast;             // dark text is drawn heavier, as browsers do (blending in linear light thins it):
                            // 0 the usual amount, 0.5 half of it, 2 twice, below 0 none. Light text never is
  const char *features;     // OpenType features: "tnum, -liga, ss01=2" (on, off, a value); NULL: the font's defaults
} ek_text_style_t;

ek_font_t ek_font_load(ek_t *e, const char *path);
ek_font_t ek_font_builtin(ek_t *e, ek_font_builtin_t which);
// Glyphs a font lacks come from its fallbacks (up to 7, tried in order).
bool      ek_font_add_fallback(ek_t *e, ek_font_t font, ek_font_t fallback);
void      ek_font_unload(ek_t *e, ek_font_t font);

void      ek_draw_text(ek_t *e, const char *text, ek_vec2_t position, f32 size, ek_color_t color);
// Formatted with sp_fmt: ek_draw_textf(e, pos, 16, EK_WHITE, "fps {}", sp_fmt_float(fps)).
void      ek_draw_textf(ek_t *e, ek_vec2_t position, f32 size, ek_color_t color, const char *fmt, ...);
void      ek_draw_text_pro(ek_t *e, sp_str_t text, ek_vec2_t position, const ek_text_style_t *style);
// The size of the text's box as ek_draw_text_pro would draw it.
ek_vec2_t ek_measure_text(ek_t *e, sp_str_t text, const ek_text_style_t *style);
// Text's outlines added to a shape, placed as ek_draw_text would put them at
// position (style's font and size; wrapping and alignment too): for morphs,
// outlines that write themselves in (ek_shape_partial), hit tests. False for
// the pixel font (no outlines) or when the shape runs out of room.
bool ek_shape_add_text(ek_t *e, ek_shape_t *shape, sp_str_t text, ek_vec2_t position, const ek_text_style_t *style);
// Builds an ek_shape_t directly from text or a LaTeX math formula (centred or
// positioned), ready for ek_morph_make / ek_draw_shape_morph / 3D extrusion.
ek_shape_t ek_shape_from_text(ek_t *e, ek_arena_t *arena, sp_str_t text, ek_vec2_t position, const ek_text_style_t *style);

// Shapes and text on images (image/ek_image.h). scratch only during the call. A paint without a colour takes the
// text style's.
void ek_image_fill_shape(ek_arena_t *scratch, ek_image_t target, const ek_shape_t *shape, ek_vec2_t position, const ek_image_paint_t *paint);
void ek_image_stroke_shape(ek_arena_t *scratch, ek_image_t target, const ek_shape_t *shape, ek_vec2_t position, f32 width, const ek_image_paint_t *paint);
bool ek_image_draw_text(ek_t *e, ek_arena_t *scratch, ek_image_t target, sp_str_t text, ek_vec2_t position, const ek_text_style_t *style,
                        const ek_image_paint_t *paint);

// Math typesetting: LaTeX math rendered through
// Latin Modern Math's OpenType MATH table & Slug (exact curves at any zoom).
typedef struct {
  ek_font_t font;        // 0: ek_font_math(e) (Latin Modern Math)
  f32 size;              // em size in pixels; 0: 32
  ek_color_t color;      // all zero: white
  bool inline_style;     // false: TeX display style; true: inline text style
  ek_text_method_t method; // 0: AUTO (Slug)
} ek_latex_style_t;

typedef enum {
  EK_MORPH_MATCH = 0,    // TransformMatchingTex: \ek{key} + LCS glyphs glide, unmatched fade
  EK_MORPH_REPLACE,      // outline curve morph between the whole formulas (ek_morph_make)
  EK_MORPH_WRITE,        // staggered outline write-in (ek_shape_partial) then fill fade-in
} ek_latex_morph_kind_t;

ek_font_t        ek_font_math(ek_t *e); // Latin Modern Math (loaded on demand on lane 0)
ek_latex_layout_t ek_latex_layout(ek_t *e, ek_arena_t *arena, sp_str_t tex, const ek_latex_style_t *style);
ek_vec2_t        ek_measure_math(ek_t *e, sp_str_t tex, const ek_latex_style_t *style);
void             ek_draw_latex(ek_t *e, const char *tex, ek_vec2_t position, f32 size, ek_color_t color);
void             ek_draw_latex_pro(ek_t *e, sp_str_t tex, ek_vec2_t position, const ek_latex_style_t *style);
void             ek_draw_latex_layout(ek_t *e, const ek_latex_layout_t *layout, ek_vec2_t position, const ek_latex_style_t *style);
bool             ek_shape_add_math(ek_t *e, ek_shape_t *shape, const ek_latex_layout_t *layout, ek_vec2_t position,
                                   const ek_latex_style_t *style);
ek_shape_t       ek_shape_from_math(ek_t *e, ek_arena_t *arena, sp_str_t tex, ek_vec2_t position, const ek_latex_style_t *style);
// Morphs between two laid-out formulas at t in 0..1 (position is the top-left
// of the interpolated box; EK_MORPH_WRITE draws `to` when non-NULL else `from`).
void             ek_draw_latex_morph(ek_t *e, const ek_latex_layout_t *from, const ek_latex_layout_t *to, ek_vec2_t position,
                                    const ek_latex_style_t *style, f32 t, ek_latex_morph_kind_t kind);
// One-call vector morph between any two shapes (shape <-> text <-> math <-> projected 3D mesh).
void             ek_draw_shape_morph(ek_t *e, const ek_shape_t *from, const ek_shape_t *to, f32 t, const ek_shape_style_t *style);

// Draw state: applies to this lane's following draws and returns the
// previous value (an ek_lane_assist item starts with lane 0's). The scope
// macros below set and restore it around a block.
//
// Order within a target: layer (-128..127, higher on top), then depth (higher
// on top: depth = y sorts a top-down scene), then the order the calls were
// written in.
typedef enum {
  EK_BLEND_ALPHA = 0, // over (the default)
  EK_BLEND_ADD,       // light: adds
  EK_BLEND_MULTIPLY,  // shade: multiplies
  EK_BLEND_OPAQUE,    // replaces, alpha included
} ek_blend_t;

typedef struct {
  bool on;
  ek_rect_t rect; // target pixels; cameras don't move it
} ek_clip_t;

s32        ek_draw_layer(ek_t *e, s32 layer);
f32        ek_draw_depth(ek_t *e, f32 depth);
ek_blend_t ek_draw_blend(ek_t *e, ek_blend_t blend);
ek_clip_t  ek_draw_clip(ek_t *e, ek_clip_t clip); // drawing only inside a rectangle

// Views: where the following draws go and through which camera, 2D or 3D,
// until ek_view_end (nesting works). Lane 0, outside assists. A zeroed view
// is the default target without a camera.
//
// With camera3d the view is a 3D scene (the 3D section below): 3D draws go
// into it, and its picture lands on the target at the layer and depth current
// at ek_view_begin, after what was drawn before it, like a 2D draw: 2D under
// it comes first, 2D after it (inside the view too: a HUD) goes over it.
typedef struct ek_camera3d ek_camera3d_t;
typedef struct ek_scene3d ek_scene3d_t;

typedef struct {
  ek_texture_t target;             // a render target; 0: the default target (the canvas, or the window)
  bool screen;                     // the window at its own pixels, over the canvas (UI); the default without one. Not with target
  const ek_camera2d_t *camera;     // NULL: none (copied at begin)
  const ek_camera3d_t *camera3d;   // a 3D view through this camera (copied at begin); not with camera
  const ek_scene3d_t *scene;       // 3D: the scene's look (lighting, shadows, MSAA); NULL: the defaults
  ek_rect_t viewport;              // 3D: the part of the target the scene fills (split screens); zero: all of it
  bool clear;                      // clear the view's target before its first draw this frame (the screen: the bars)
  ek_color_t clear_color;
} ek_view_t;

void ek_view_begin(ek_t *e, const ek_view_t *view);
void ek_view_end(ek_t *e);

// Shaders: a game's own fragment program for texture draws (post effects,
// palettes, distortions). It is a .bento beside the game's main.c with a
// fragment entry effect_fs that imports ek_sprite_shared (its header shows the
// input to declare and the helpers); the builder compiles it into data/. Inside
// EK_SHADER, texture draws go through it after the engine's vertex program, so
// cameras, layers, blends and order stay as they are; the params (at most 4 KB)
// are copied into the frame once and the program reads them (draw only
// textures inside: shapes and text would go through it too, without them;
// 3D views inside are drawn without it). A post effect:
// draw a view into a render target, then draw that texture in EK_SHADER. Load
// and unload on lane 0 outside ek_draw_begin/end; draw on any lane.
typedef struct { u32 v; } ek_shader_t;
typedef struct {
  ek_shader_t shader; // 0: the engine's
  u32 params;         // ek_shader_params's
} ek_shader_use_t;

ek_shader_t ek_shader_load(ek_t *e, const char *name); // data/<name>.spv (or .wgsl); 0 (and a log) on failure
void        ek_shader_unload(ek_t *e, ek_shader_t shader);
u32         ek_shader_params(ek_t *e, const void *params, u32 size); // copied into this frame; UINT32_MAX: no room
ek_shader_use_t ek_draw_shader(ek_t *e, ek_shader_use_t use);         // returns the one before

// Scopes: EK_VIEW(e, .camera = &cam) { ...draws... } and the like; different
// ones may share a line (EK_LAYER(e, -1) EK_CAMERA_3D(e, &cam) { ... }).
// Leaving the block with break or return skips the restore: don't.
#define EK_CONCAT2(a, b) a##b
#define EK_CONCAT(a, b) EK_CONCAT2(a, b)
#define EK_SCOPE_VAR(name) EK_CONCAT(name, __LINE__)
#define EK_VIEW(e, ...)                                                                          \
  for (int EK_SCOPE_VAR(ek_view_once_) = (ek_view_begin((e), &(ek_view_t){ __VA_ARGS__ }), 0);       \
       !EK_SCOPE_VAR(ek_view_once_); EK_SCOPE_VAR(ek_view_once_) = 1, ek_view_end(e))
#define EK_CAMERA(e, camera_ptr) EK_VIEW((e), .camera = (camera_ptr))
#define EK_CAMERA_3D(e, camera_ptr) EK_VIEW((e), .camera3d = (camera_ptr))
#define EK_LAYER(e, layer)                                                                       \
  for (s32 EK_SCOPE_VAR(ek_layer_prev_) = ek_draw_layer((e), (layer)), EK_SCOPE_VAR(ek_layer_once_) = 0;    \
       !EK_SCOPE_VAR(ek_layer_once_); EK_SCOPE_VAR(ek_layer_once_) = 1, ek_draw_layer((e), EK_SCOPE_VAR(ek_layer_prev_)))
#define EK_DEPTH(e, depth)                                                                       \
  for (f32 EK_SCOPE_VAR(ek_depth_prev_) = ek_draw_depth((e), (depth)), EK_SCOPE_VAR(ek_depth_once_) = 0;    \
       EK_SCOPE_VAR(ek_depth_once_) == 0.0f; EK_SCOPE_VAR(ek_depth_once_) = 1.0f, ek_draw_depth((e), EK_SCOPE_VAR(ek_depth_prev_)))
#define EK_BLEND(e, blend)                                                                       \
  for (ek_blend_t EK_SCOPE_VAR(ek_blend_prev_) = ek_draw_blend((e), (blend)), *EK_SCOPE_VAR(ek_blend_once_) = &EK_SCOPE_VAR(ek_blend_prev_); \
       EK_SCOPE_VAR(ek_blend_once_); ek_draw_blend((e), EK_SCOPE_VAR(ek_blend_prev_)), EK_SCOPE_VAR(ek_blend_once_) = NULL)
#define EK_ANTIALIAS(e, on)                                                                      \
  for (bool EK_SCOPE_VAR(ek_aa_prev_) = ek_draw_antialias((e), (on)), EK_SCOPE_VAR(ek_aa_once_) = false;  \
       !EK_SCOPE_VAR(ek_aa_once_); EK_SCOPE_VAR(ek_aa_once_) = true, ek_draw_antialias((e), EK_SCOPE_VAR(ek_aa_prev_)))
#define EK_CLIP(e, clip_rect)                                                                    \
  for (ek_clip_t EK_SCOPE_VAR(ek_clip_prev_) = ek_draw_clip((e), (ek_clip_t){ true, (clip_rect) }), \
       *EK_SCOPE_VAR(ek_clip_once_) = &EK_SCOPE_VAR(ek_clip_prev_);                                       \
       EK_SCOPE_VAR(ek_clip_once_); ek_draw_clip((e), EK_SCOPE_VAR(ek_clip_prev_)), EK_SCOPE_VAR(ek_clip_once_) = NULL)
#define EK_SHADER(e, shader, params_ptr, params_size)                                              \
  for (ek_shader_use_t EK_SCOPE_VAR(ek_shader_prev_) = ek_draw_shader((e), (ek_shader_use_t){ (shader),               \
         ek_shader_params((e), (params_ptr), (params_size)) }),                                                     \
       *EK_SCOPE_VAR(ek_shader_once_) = &EK_SCOPE_VAR(ek_shader_prev_);                                             \
       EK_SCOPE_VAR(ek_shader_once_); ek_draw_shader((e), EK_SCOPE_VAR(ek_shader_prev_)), EK_SCOPE_VAR(ek_shader_once_) = NULL)

// ---------------------------------------------------------------------------
// 3D. Right-handed with +Y up, the
// camera looking down -Z (glTF's way); ek_math.h has the vectors, matrices,
// quaternions, bounds and rays. Angles here are degrees.
//
// A view with a 3D camera is a scene: EK_CAMERA_3D(e, &camera) { ... } or
// EK_VIEW(e, .camera3d = &camera, .scene = &look, ...) { ... } (ek_view_t
// above). Its picture sorts with the 2D draws of its target like one of them
// (EK_LAYER(e, -1) EK_CAMERA_3D(...) puts it under the layer-0 2D), over
// ek_clear's colour where nothing was drawn. Meshes draw lit (glTF's
// metallic-roughness materials, directional, point and spot lights, a shadow
// map from the sun), antialiased (4x MSAA) and tonemapped from HDR. Mesh draws
// from any lane (ek_lane_assist) batch into instanced draw calls; the picture
// is the same on any lane count.

typedef struct { u32 v; } ek_mesh_t;
typedef struct { u32 v; } ek_environment_t; // 0: none
typedef struct { u32 v; } ek_material_t; // 0: the default (white, rough plastic)

typedef enum {
  EK_PROJECTION_PERSPECTIVE = 0,
  EK_PROJECTION_ORTHOGRAPHIC,
} ek_projection_t;

// A 3D camera. A zeroed camera sits at the origin looking down -Z.
struct ek_camera3d {
  ek_vec3_t position;
  ek_vec3_t target;           // what it looks at; equal to position: down -Z
  ek_vec3_t up;               // zero: +Y
  f32 fov;                    // perspective: vertical degrees (0: 60); orthographic: the view's height in world units (0: 10)
  f32 z_near;                 // 0: 0.1 (orthographic: 0.1 in front, a long way behind is cut too)
  f32 z_far;                  // 0: no far plane (perspective); 1000 (orthographic)
  ek_projection_t projection;
};

// The camera's matrices; aspect is width / height (ek_camera3d_ray and the
// scene use the target's).
ek_mat4_t ek_camera3d_view(const ek_camera3d_t *camera);
ek_mat4_t ek_camera3d_projection(const ek_camera3d_t *camera, f32 aspect);
// The ray through a point of the default target (draw coordinates, as
// ek_mouse_pos gives): mouse picking with ek_ray_* (ek_math.h).
ek_ray_t  ek_camera3d_ray(ek_t *e, const ek_camera3d_t *camera, ek_vec2_t point);
// Where a world point lands on the default target (draw coordinates); false
// behind the camera.
bool      ek_camera3d_to_screen(ek_t *e, const ek_camera3d_t *camera, ek_vec3_t world, ek_vec2_t *out);
// Ready-made controllers, on lane 0 from ek_game_frame. Orbit (model viewers,
// editors): left drag turns around the target, right or middle drag pans,
// the wheel zooms; the right stick turns. Fly: hold the right button to look
// (relative mouse), WASD to move, Q and E down and up, shift faster; the left
// stick moves, the right looks. speed: units a second (0: 5).
void      ek_camera3d_orbit(ek_t *e, ek_camera3d_t *camera);
void      ek_camera3d_fly(ek_t *e, ek_camera3d_t *camera, f32 speed);

// How much a scene spends on the GPU (ek_scene3d_t.quality). Each level
// fills the fields left at zero; fields set by the game win.
//   high:   4x MSAA, the sun's shadows in 4 cascades of 1024 texels, full size
//   medium: no MSAA, 3 cascades of 1024, dynamic resolution (scale 0.5 to 1)
//   low:    no MSAA, 2 cascades of 512, dynamic resolution (scale 0.5 to 1)
// Dynamic resolution renders the 3D image smaller when the GPU's frame time
// (ek_stats().gpu_ms) runs past the frame's budget (the frame target, or
// 60 Hz), and back up when there is room; render_scale set by the
// game turns it off. Replays hold it at full size (their pixels repeat).
// Auto: high on a discrete GPU, medium on an integrated one and on the web
// (where an integrated GPU is the common case and the browser doesn't say).
typedef enum {
  EK_QUALITY_AUTO,
  EK_QUALITY_LOW,
  EK_QUALITY_MEDIUM,
  EK_QUALITY_HIGH,
} ek_quality_t;

// A scene's look (ek_view_t.scene). A zeroed one: a soft sky-and-ground
// ambient, exposure 1, the sun's shadows 40 units out, and the quality the
// GPU suits (EK_QUALITY_AUTO: above). 3D views don't nest; up to 8 a frame.
struct ek_scene3d {
  ek_color_t ambient_sky;      // sRGB light from above, fading to ambient_ground below; both all zero: the default
  ek_color_t ambient_ground;
  f32 exposure;                // 0 counts as 1
  f32 shadow_distance;         // world units from the camera that the sun's shadows reach; 0: 40
  u32 shadow_size;             // texels a side of each sun cascade (spot and point light faces: half); 0: the quality's
  u32 shadow_cascades;         // the sun's shadow maps, nearest sharpest: 1 to 4; 0: the quality's
  f32 shadow_softness;         // soft sun shadows: their edges blurred over about this many world units (16 taps, a
                               // receiver-plane bias); 0: hard (a 3x3 filter over the texels)
  bool no_msaa;                // no MSAA whatever the quality
  f32 render_scale;            // the 3D image's size against the view's, 0.25 to 1, stretched over the view (filtered):
                               // a fraction of the pixels to light. 0: the quality's (dynamic for low and medium)
  ek_quality_t quality;        // EK_QUALITY_AUTO: the GPU's (above)
  ek_environment_t environment; // image-based lighting from a sky or an HDR photo, in place of the ambient pair
  f32 environment_intensity;   // 0 counts as 1
  bool sky;                    // draw the environment behind the scene (it is then opaque: 2D under it is hidden)
  f32 sky_blur;                // 0 sharp .. 1 as blurred as the roughest reflections
  f32 bloom;                   // glow round what is brighter than bloom_threshold: 0 none; 0.5 to 1 a soft one, 4 at most
  f32 bloom_threshold;         // the brightness (after exposure) where glow starts; 0 counts as 1 (white)
  f32 vignette;                // 0 none .. 1 the corners black: darker towards the image's edges
  ek_color_t grade;            // sRGB, multiplied into the tonemapped image (a warm or cool cast); all zero: none
  // Ink: lines drawn where depth or the surface's direction breaks (silhouettes, creases), and short shadows found
  // on the image itself where objects meet (contact shadows, towards the shadowing directional light). Either one
  // costs one more pass of the opaque meshes and one full-screen pass; neither: nothing.
  f32 outline;                 // the lines' width in pixels (1 to 4 read well; none inside EK_MESH_NO_SHADOW meshes); 0: none
  ek_color_t outline_color;    // sRGB, alpha their opacity; all zero: a warm near-black
  f32 contact_shadows;         // 0 none .. 1 black: how dark (needs a directional light with shadows)
  f32 contact_length;          // how far they reach from a contact, world units; 0 counts as 0.5
  // Ambient occlusion: corners, creases and the ground under things darken, found on the image at half its size and
  // multiplied into it (see-through meshes too). The pass of the opaque meshes above, shared with it, and two
  // full-screen passes. Scene programs (ek_draw_shader3d) neither cast nor get it.
  f32 occlusion;               // 0 none; 1 what the geometry says; up to 4, darker
  f32 occlusion_radius;        // how far away things shade, world units; 0 counts as 0.5
  bool depth;                  // keep the scene's depth and normals for ek_scene_depth (that pass of the meshes)
  // Fog: haze that thickens with distance and thins out with height (exponential height fog), over meshes, scene
  // programs and the sky, in the colour of the sky near the horizon (or fog_color), glowing towards the sun (the
  // first directional light). Applied as each pixel is lit: no extra pass.
  f32 fog;                     // how thick at fog_base, per world unit: 0 none; 0.002 a hazy distance, 0.05 a mist
  f32 fog_height;              // it thins by e every this many units up; 0: 30
  f32 fog_base;                // the height where it is fog thick (lower down it is thicker still)
  ek_color_t fog_color;        // sRGB; all zero: the environment's sky near the horizon (or the ambient pair)
  f32 fog_sun;                 // the glow towards the sun, 0 none .. 1
  f32 fog_max;                 // the most it hides, 0..1 (distant hills stay faintly seen); 0 counts as 1
};

// The depth and normals of the frame's last 3D view that asked (ek_scene3d_t.depth), for a game's own 2D shaders
// (EK_SHADER): soft fog, scans, outlines, water edges. Call it after that view ends and draw it in the same frame, over
// the view; next frame, ask again. RGBA16F, the size of the 3D image (ek_texture_width): xyz the surface's normal in the
// world, w its distance along the camera's forward, 0 where nothing is (negative on EK_MESH_NO_SHADOW meshes). Opaque
// meshes only. Read it at texel centres: blended, its edges lie between two surfaces. 0: no view asked. Lane 0.
ek_texture_t ek_scene_depth(ek_t *e);

// Environments: the light all around a scene, for reflections and ambient
// light (image-based lighting), and its background (ek_scene3d_t.sky). Baked
// once on the CPU across lanes (a 512-wide sky: 40 ms on 19 lanes, 0.4 s on
// one; 1024 wide: 4x that), at load, not every frame: GGX-prefiltered
// reflections for every roughness and 9 spherical harmonics. Lane 0, outside
// ek_draw_begin/end. The environment lights only what lights don't: keep the
// sun as a directional light for its shadows (ek_sky_t's sun is the disc you
// see and the highlight it makes, not its light).
typedef struct {
  ek_vec3_t sun_direction;     // where sunlight goes, like ek_light_directional's; zero: no sun disc
  ek_color_t sun_color;        // sRGB; all zero: white
  f32 sun_intensity;           // the disc's brightness (40 times this, to show in reflections); 0 counts as 1
  f32 sun_size;                // degrees across the disc; 0: 2
  ek_color_t zenith, horizon, ground; // sRGB; all three zero: a clear day
  f32 intensity;               // the whole sky's; 0 counts as 1
  u32 size;                    // the baked map's width in texels, a power of two from 16 to 4096 (height: half); 0: 512
} ek_sky_t;

ek_environment_t ek_environment_sky(ek_t *e, const ek_sky_t *sky);
// An equirect (lat-long) Radiance .hdr from packaged data (Poly Haven's HDRIs
// are these). Baked at up to 1024 texels wide. 0 (and a log) on failure.
ek_environment_t ek_environment_load(ek_t *e, const char *path);
void             ek_environment_unload(ek_t *e, ek_environment_t environment);

// Lights, for the current scene: lane 0, up to 64 a scene. intensity 1 shows
// a white surface facing a white light at its full colour (0 counts as 1).
// Directional lights shine along direction (the sun; shadows: it casts the
// scene's shadow map, the first one that asks); point and spot lights fade
// out at range (0: 10); a spot's cone is angle degrees across (0: 90),
// softening over its outer fifth.
typedef enum {
  EK_LIGHT_DIRECTIONAL = 0,
  EK_LIGHT_POINT,
  EK_LIGHT_SPOT,
} ek_light_kind_t;

typedef struct {
  ek_light_kind_t kind;
  ek_vec3_t position;  // point, spot
  ek_vec3_t direction; // directional, spot; zero: straight down
  ek_color_t color;    // all zero: white
  f32 intensity;
  f32 range;
  f32 angle;           // spot: degrees across the full cone
  f32 softness;        // spot: the share of the cone (0..1) over which it fades; 0: 0.2
  bool shadows;        // directional: cascades (the first that asks); spot: one map; point: six (24 spot maps or 4 point lights a scene)
} ek_light_t;

void ek_light_directional(ek_t *e, ek_vec3_t direction, ek_color_t color, f32 intensity, bool shadows);
void ek_light_point(ek_t *e, ek_vec3_t position, ek_color_t color, f32 intensity, f32 range);
void ek_light_spot(ek_t *e, ek_vec3_t position, ek_vec3_t direction, ek_color_t color, f32 intensity, f32 range, f32 angle);
void ek_light_pro(ek_t *e, const ek_light_t *light);

// Meshes: geometry on the GPU. Lane 0, outside the frame's rendering (from
// ek_game_init or ek_game_frame); creating one waits for the GPU: for
// loading. ek_mesh_data_t (render/ek_mesh.h) takes positions with optional
// normals (else smooth ones are made), uvs, colours and indices. The shapes
// are centred on the origin, round ones about +Y; detail arguments of 0
// take a default. 0 (and a log) when the data is wrong or mesh memory full.
ek_mesh_t ek_mesh_create(ek_t *e, const ek_mesh_data_t *data);
ek_mesh_t ek_mesh_cube(ek_t *e, f32 width, f32 height, f32 depth);
ek_mesh_t ek_mesh_plane(ek_t *e, f32 width, f32 depth, u32 x_divisions, u32 z_divisions); // XZ, facing +Y
ek_mesh_t ek_mesh_sphere(ek_t *e, f32 radius, u32 rings, u32 slices);
ek_mesh_t ek_mesh_cylinder(ek_t *e, f32 radius, f32 height, u32 slices);
ek_mesh_t ek_mesh_cone(ek_t *e, f32 radius, f32 height, u32 slices);
ek_mesh_t ek_mesh_torus(ek_t *e, f32 radius, f32 tube_radius, u32 rings, u32 sides);
ek_mesh_t ek_mesh_capsule(ek_t *e, f32 radius, f32 height, u32 rings, u32 slices); // height: the straight part
ek_mesh_t ek_mesh_disk(ek_t *e, f32 radius, u32 sides);                             // XZ, facing +Y
ek_mesh_t ek_mesh_triangle(ek_t *e, ek_vec3_t a, ek_vec3_t b, ek_vec3_t c);          // counter-clockwise faces you
ek_aabb_t ek_mesh_bounds(ek_t *e, ek_mesh_t mesh);
bool      ek_mesh_update(ek_t *e, ek_mesh_t mesh, const ek_mesh_data_t *data); // same vertex count; in ek_game_frame it never waits
void      ek_mesh_unload(ek_t *e, ek_mesh_t mesh);
// 2D <-> 3D geometry & morph helpers: project a 3D mesh into a 2D ek_shape_t
// (for 3D -> 2D shape/text/math morphs), or triangulate/extrude any 2D shape
// (including text & formulas!) into a 3D mesh (depth == 0: flat double-sided).
ek_shape_t     ek_shape_from_mesh(ek_arena_t *arena, const ek_mesh_data_t *mesh, ek_mat4_t mvp, ek_rect_t viewport);
ek_mesh_data_t ek_mesh_data_from_shape(ek_arena_t *arena, const ek_shape_t *shape, f32 world_scale, f32 depth);
ek_mesh_t      ek_mesh_from_shape(ek_t *e, const ek_shape_t *shape, f32 world_scale, f32 depth);

// Materials (glTF's metallic-roughness). A zeroed config is white rough
// plastic. Lane 0. Textures sample with their own filter, wrap and mipmaps
// (ek_texture_config_t: mipmaps for surfaces; linear for the data maps).
typedef enum {
  EK_ALPHA_OPAQUE = 0,
  EK_ALPHA_MASK,  // cut out where alpha is under alpha_cutoff (leaves, fences)
  EK_ALPHA_BLEND, // see-through (glass): drawn after the opaque, back to front
} ek_alpha_mode_t;

typedef struct {
  ek_color_t color;        // sRGB base colour; all zero: white
  ek_texture_t texture;    // 0: none; else its texels times color
  f32 metallic;            // 0 (dielectric) .. 1 (metal)
  f32 roughness;           // 0..1; 0 counts as 0.5 (a mirror: 0.02)
  ek_texture_t metal_rough_texture; // linear; green times roughness, blue times metallic (glTF's; ORM maps fit)
  ek_texture_t normal_texture;      // linear; tangent space, OpenGL's (+Y up the texture: "nor_gl")
  f32 normal_scale;                 // the bumps' strength; 0 counts as 1
  ek_texture_t occlusion_texture;   // linear; red: how much ambient light reaches (an ORM map's red)
  f32 occlusion_strength;           // 0 counts as 1
  ek_color_t emissive;     // sRGB glow, times emissive_strength (0: 1)
  ek_texture_t emissive_texture; // times emissive
  f32 emissive_strength;
  ek_alpha_mode_t alpha;
  f32 alpha_cutoff;        // EK_ALPHA_MASK: 0 counts as 0.5
  f32 transmission;        // 0 (opaque) .. 1 (see-through glass refracting the scene behind)
  f32 ior;                 // index of refraction (glass: 1.5, water: 1.33); 0 counts as 1.5
  f32 thickness;           // refraction thickness in world units; 0 counts as 0.5
  ek_texture_t transmission_texture; // linear; red multiplies transmission (glTF KHR_materials_transmission)
  bool double_sided;       // both faces drawn and lit
  bool unlit;              // the colour as it is: no lights, no shadows
} ek_material_config_t;

ek_material_t ek_material_create(ek_t *e, const ek_material_config_t *config);
void          ek_material_update(ek_t *e, ek_material_t material, const ek_material_config_t *config);
void          ek_material_unload(ek_t *e, ek_material_t material);

// Draws, inside a scene, from any lane. transform places the mesh (model to
// world: ek_mat4_translate and friends, ek_transform_to_mat4); tint
// multiplies the material's colour (all zero: white).
enum {
  EK_MESH_NO_SHADOW = 1u << 0, // casts no shadow
};
void ek_draw_mesh(ek_t *e, ek_mesh_t mesh, ek_material_t material, ek_mat4_t transform);
void ek_draw_mesh_pro(ek_t *e, ek_mesh_t mesh, ek_material_t material, ek_mat4_t transform, ek_color_t tint, u32 flags);
// Shapes in one call, with the default material in a colour,
// batched like any mesh.
void ek_draw_cube(ek_t *e, ek_vec3_t center, ek_vec3_t size, ek_color_t color);
void ek_draw_sphere(ek_t *e, ek_vec3_t center, f32 radius, ek_color_t color);
void ek_draw_cylinder(ek_t *e, ek_vec3_t a, ek_vec3_t b, f32 radius, ek_color_t color); // between the end centres
void ek_draw_cone(ek_t *e, ek_vec3_t base, ek_vec3_t apex, f32 radius, ek_color_t color);
void ek_draw_capsule(ek_t *e, ek_vec3_t a, ek_vec3_t b, f32 radius, ek_color_t color);  // between the sphere centres
void ek_draw_plane(ek_t *e, ek_vec3_t center, ek_vec2_t size, ek_color_t color);         // XZ, facing +Y
// Flat shapes, lit on both faces (ek_draw_triangle's and friends' twins).
void ek_draw_triangle_3d(ek_t *e, ek_vec3_t a, ek_vec3_t b, ek_vec3_t c, ek_color_t color);
void ek_draw_quad_3d(ek_t *e, ek_vec3_t a, ek_vec3_t b, ek_vec3_t c, ek_vec3_t d, ek_color_t color); // corners in order around it
void ek_draw_circle_3d(ek_t *e, ek_vec3_t center, ek_vec3_t normal, f32 radius, ek_color_t color);
void ek_draw_ring_3d(ek_t *e, ek_vec3_t center, ek_vec3_t normal, f32 inner, f32 outer, ek_color_t color);

// Billboards: a texture standing in the scene,
// turned to the camera, unlit, see-through where it is (blended back to
// front with the see-through meshes; no shadows). size: world units tall,
// as wide as the texture's aspect. pro: src (texture pixels; zero: all of it;
// a negative size flips), size in world units, origin (world units from the
// quad's centre, x right, y up) placed at position and turned about,
// rotation degrees clockwise as the camera sees it, up: zero to face the
// camera fully, or an axis it turns about only (trees, lamp posts).
void ek_draw_billboard(ek_t *e, ek_texture_t texture, ek_vec3_t position, f32 size, ek_color_t tint);
void ek_draw_billboard_pro(ek_t *e, ek_texture_t texture, ek_rect_t src, ek_vec3_t position, ek_vec3_t up, ek_vec2_t size,
                           ek_vec2_t origin, f32 rotation, ek_color_t tint);

// Models: glTF scenes cooked for ek (a game's assets/ folder is cooked into
// its data at build time; by hand: out/tools/ek_cook model in.gltf
// out.ekmodel): meshes, glTF's materials with every map, the images, the
// node tree), loaded from packaged data with mipmapped textures and drawn in
// one call (each primitive an instanced mesh draw, so many copies of a model
// batch). Load and unload on lane 0 outside ek_draw_begin/end; draw inside a
// 3D view from any lane. No skins or animations yet.
typedef struct { u32 v; } ek_model_t;

ek_model_t ek_model_load(ek_t *e, const char *path); // 0 (and a log) on failure
void       ek_model_unload(ek_t *e, ek_model_t model);
ek_aabb_t  ek_model_bounds(ek_t *e, ek_model_t model); // model space, every node in place
void       ek_draw_model(ek_t *e, ek_model_t model, ek_mat4_t transform);
void       ek_draw_model_pro(ek_t *e, ek_model_t model, ek_mat4_t transform, ek_color_t tint, u32 flags); // EK_MESH_* flags

// Splats: clouds of small discs (surfels) drawn in a 3D view after its opaque
// meshes, back to front among themselves and blended, each a flat Gaussian
// projected to the screen, cut to a crisp disc or faded softly, and lit by the
// view's ambient light and its first 16 lights (no shadows). ek_splats_load
// turns a cooked model into one: a disc for each cell of a grid `spacing` wide
// that its surfaces pass through (each side apart), with the surface's mean
// colour (base colour, texture and vertex colour) and normal; the same cloud
// on any lane count. The GPU projects and sorts them (EK_SPLAT_SORT=cpu: the
// lanes sort). Pixel-art looks: draw the view small and scale it up through a
// shader (ek_shader_load). Make and destroy on lane 0 outside
// ek_draw_begin/end; draw inside a 3D view, on lane 0. 2^21 splats in every
// cloud together.
typedef struct { u32 v; } ek_splats_t;

typedef struct {
  ek_vec3_t position;
  f32 radius;
  ek_vec3_t normal;  // zero: +Y
  ek_color_t color;  // straight alpha
} ek_splat_t;

typedef struct {
  f32 scale;     // the discs' radius times this; 0 counts as 1
  f32 opacity;   // 0 counts as 1
  f32 thickness; // a disc's depth against its radius; 0 counts as 0.45
  u32 bands;     // the light in this many steps (a toon look); 0: smooth
  bool soft;     // a Gaussian's falloff, not a crisp edge
  bool unlit;    // the colours as they are
} ek_splat_style_t;

ek_splats_t ek_splats_create(ek_t *e, const ek_splat_t *splats, u32 count); // 0 (and a log) when they don't fit
// A cooked model (as ek_model_load reads), every node in place, as splats in
// arena (to look at or change before ek_splats_create). A disc's radius is
// spacing * 0.7. 0 (and a log) on failure, or when the spacing would take
// more than 2^24 samples.
u32         ek_splats_from_model(ek_t *e, const char *path, f32 spacing, ek_arena_t *arena, ek_splat_t **out);
ek_splats_t ek_splats_load(ek_t *e, const char *path, f32 spacing); // ek_splats_from_model, then ek_splats_create
void        ek_splats_destroy(ek_t *e, ek_splats_t splats);
u32         ek_splats_count(ek_t *e, ek_splats_t splats);
void        ek_draw_splats(ek_t *e, ek_splats_t splats, ek_mat4_t transform);
void        ek_draw_splats_pro(ek_t *e, ek_splats_t splats, ek_mat4_t transform, const ek_splat_style_t *style);

// Scene programs: a game's own geometry in a 3D scene, made by its vertex
// program from nothing but an index (grass, foliage, water, terrain), lit
// like the meshes. A .bento beside the game's main.c with entries scene_vs
// and scene_fs (and shadow_vs to cast shadows) that imports ek_scene_shared
// (ek/shaders/ek_scene_shared.bento: the bindings to declare, the scene's uniform,
// ek_scene_shared::shade for the scene's lights, shadows and environment,
// ek_scene_shared::fog). Drawn after the opaque meshes, depth tested and written,
// MSAA as the scene; each draw is vertices x instances with its params
// (copied into the frame: at most 64 KB, after the draw's header in the
// program's storage(0)), up to 4 game buffers (storage(4) to (7)) and 4
// textures. bounds (world; all zero: none) culls it against the camera and
// each shadow view. Load and unload on lane 0 outside ek_draw_begin/end;
// draw inside a 3D view on lane 0, 64 a scene. Not in the ink pass yet.
typedef struct { u32 v; } ek_shader3d_t;
// Game buffers: data on the GPU the game's programs read every frame
// (heights, instance data). Lane 0; ek_buffer_update inside a frame goes
// through the frame's memory (no wait) and lands before the frame's draws.
typedef struct { u32 v; } ek_buffer_t;

enum {
  EK_SHADER3D_CULL_BACK = 1u << 1, // back faces (clockwise) aren't drawn; default: both
};

typedef struct {
  u32 vertices;              // per instance (with indices: indices per instance)
  u32 instances;             // 0 counts as 1
  ek_buffer_t indices;       // u32 vertex indices from the buffer's start, the same for each instance; 0: none
  const void *params;
  u32 params_size;
  ek_buffer_t buffers[4];
  ek_texture_t textures[4];  // 0: white
  ek_aabb_t bounds;
  u32 flags;                 // EK_MESH_NO_SHADOW, EK_SHADER3D_CULL_BACK
  // Casts only into the sun's shadow cascades that start nearer the camera than this; 0: all. Small things
  // (blades, pebbles) are lost in far cascades' big texels and only cost their vertices there again.
  f32 shadow_distance;
} ek_shader3d_draw_t;

ek_shader3d_t ek_shader3d_load(ek_t *e, const char *name); // data/<name>.spv (or .wgsl); 0 (and a log) on failure
void          ek_shader3d_unload(ek_t *e, ek_shader3d_t shader);
void          ek_draw_shader3d(ek_t *e, ek_shader3d_t shader, const ek_shader3d_draw_t *draw);
ek_buffer_t   ek_buffer_create(ek_t *e, const void *data, u64 size); // data NULL: zeros; 0 (and a log) on failure
bool          ek_buffer_update(ek_t *e, ek_buffer_t buffer, u64 offset, const void *data, u64 size);
void          ek_buffer_unload(ek_t *e, ek_buffer_t buffer);
// size bytes of a buffer from offset (multiples of 4) back from the GPU, as this
// frame's dispatches and draws leave them: ek_readback_status, then
// ek_readback_take_bytes (a few frames later), or ek_readback_free. Lane 0; {0}
// when all 8 readbacks are in use or the range is outside the buffer.
ek_readback_t ek_buffer_read(ek_t *e, ek_buffer_t buffer, u64 offset, u64 size);
// The game buffers a 2D shader (ek_shader_load) reads at storage(4) to (7)
// in every draw it makes, from the next ek_draw_end on (what a compute
// program wrote this frame, below); NULL: none. Lane 0; they hold until set again.
void          ek_shader_set_buffers(ek_t *e, ek_shader_t shader, const ek_buffer_t buffers[4]);

// Compute programs: a game's own work on the GPU (simulations, particles,
// culling) over game buffers. A .bento beside the game's main.c with
// [[stage(.Compute)]] entries; each dispatch sees its params as constant(0)
// (a std140 struct, at most 4 KB; zeros past what was given) and its buffers
// at storage(4) to (7), read and written. ek_compute_load makes one entry
// point (load a module's entries one by one). Dispatches go into the frame's
// GPU commands as they are made and run before its draws, in order, each
// seeing what the ones before it wrote; draws (ek_shader_set_buffers, scene
// programs) see the last ones. Load and unload on lane 0 outside
// ek_draw_begin/end; dispatch on lane 0 between them. A dispatch returns false
// when it didn't run (no frame on the GPU this time: it skipped one; the
// program or a buffer is gone; params too big).
typedef struct { u32 v; } ek_compute_t;

typedef struct {
  u32 groups[3];          // workgroups along x, y and z; 0 counts as 1
  const void *params;     // constant(0)
  u32 params_size;        // at most 4096
  ek_buffer_t buffers[4]; // storage(4) to (7); 0: none
  u32 zone;               // 1 to 31: timed under that number (ek_compute_zone_ms); 0: only in gpu_ms
  ek_buffer_t indirect;   // not 0: groups is read on the GPU, from three u32s an earlier dispatch wrote there (a
  u32 indirect_at;        // buffer of its own, not one in buffers), starting at this word: work only where there is some
} ek_compute_dispatch_t;

ek_compute_t ek_compute_load(ek_t *e, const char *name, const char *entry); // data/<name>.spv (or .wgsl); 0 (and a log) on failure
void         ek_compute_unload(ek_t *e, ek_compute_t program);
bool         ek_compute_dispatch(ek_t *e, ek_compute_t program, const ek_compute_dispatch_t *dispatch);
// Profiling: the GPU's milliseconds in one zone's dispatches, in the frame ek_stats().gpu_ms is of (a few frames
// back); 0 where it can't be timed. Zones are the game's own numbers for its stages; a frame times 256 runs of them.
// ek_compute_sort is timed as zone 31.
f32          ek_compute_zone_ms(ek_t *e, u32 zone);
// The engine's GPU sort: count u32 pairs (key, value) from the buffer's
// start, ascending by key, then value. count is a power of two from 512 (pad
// with 0xFFFFFFFF pairs). Like a dispatch: lane 0, in a frame, in order.
bool         ek_compute_sort(ek_t *e, ek_buffer_t pairs, u32 count);

// Debug drawing: unlit lines a fixed width in pixels, hidden by what's in
// front (on_top: over everything). Inside a scene, any lane.
void ek_debug_line(ek_t *e, ek_vec3_t a, ek_vec3_t b, ek_color_t color);
void ek_debug_line_pro(ek_t *e, ek_vec3_t a, ek_vec3_t b, ek_color_t color, f32 width, bool on_top);
void ek_debug_box(ek_t *e, ek_aabb_t box, ek_color_t color);
void ek_debug_box_transform(ek_t *e, ek_mat4_t transform, ek_color_t color); // the unit cube (-0.5..0.5) through it
void ek_debug_circle(ek_t *e, ek_vec3_t center, ek_vec3_t normal, f32 radius, ek_color_t color);
void ek_debug_sphere(ek_t *e, ek_vec3_t center, f32 radius, ek_color_t color);
void ek_debug_grid(ek_t *e, u32 lines, f32 spacing, ek_color_t color);      // on XZ around the origin
void ek_debug_axes(ek_t *e, ek_mat4_t transform, f32 size);                  // X red, Y green, Z blue
void ek_debug_frustum(ek_t *e, ek_mat4_t view_projection, ek_color_t color); // a camera's: ek_camera3d_view/projection
void ek_debug_arrow(ek_t *e, ek_vec3_t from, ek_vec3_t to, ek_color_t color);

#if !defined(EK_NO_PHYSICS)
  #include "physics/2d/ek_phys2d.h"

  // Physics 2D debug renderer: draws a 2D physics world into the current 2D draw pass
  // using a world-to-screen mapping (y-up physics meters -> y-down pixels at origin + scale).
  typedef struct {
    ek_vec2_t origin;       // screen pixel position of world_center (default world (0, 0))
    ek_vec2_t world_center; // world position at origin: subtracted before scaling for far-origin precision
    f32 scale;              // pixels per meter (0: 32)
    f32 force_scale;        // meters per Newton for force vectors (0: 0.005)
    f32 joint_scale;        // joint gizmo scale multiplier (0: 1.0)
    u32 flags;              // EK_PHYS_DRAW_* bitmask (0: SHAPES | JOINTS)
  } ek_phys2d_draw_config_t;

  void      ek_phys2d_debug_draw_ek(ek_t *e, ek_phys2d_world_t *w, const ek_phys2d_draw_config_t *cfg);
  void      ek_phys2d_enable_profiling(ek_t *e, ek_phys2d_world_t *w, bool enable);
  ek_vec2_t ek_phys2d_world_to_screen(ek_vec2_t world_pt, const ek_phys2d_draw_config_t *cfg);
  ek_vec2_t ek_phys2d_screen_to_world(ek_vec2_t screen_pt, const ek_phys2d_draw_config_t *cfg);
#endif

// Entities and components, for the games that want them (world/ek_world.h).
#if !defined(EK_NO_WORLD)
  #include "world/ek_world.h"
#endif

// The UI module: boxes, layout, widgets (ui/ek_ui.h).
#include "ui/ek_ui.h"

#endif
