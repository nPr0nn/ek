# How to use ek

A guide for people and coding agents writing games, tools and apps with ek. It explains how a program is put
together, the rules the engine lives by, and every function `ek/ek.h` declares. The header is the final word: each
declaration there has a comment saying exactly what it does, and this guide follows its order.

- [Your first game](#your-first-game)
- [The rules](#the-rules) (lanes, arenas, handles, units, strings, errors)
- [Recipes](#recipes) (sprites, text, sound, saves, a UI panel, 3D, physics)
- [API reference](#api-reference)
  - [The game and the window](#the-game-and-the-window) · [Time](#time) · [The machine](#the-machine) ·
    [The canvas and the window](#the-canvas-and-the-window) · [Monitors and the desktop](#monitors-and-the-desktop) ·
    [Screenshots and video capture](#screenshots-and-video-capture)
  - [Keyboard and text](#keyboard-and-text) · [Mouse and cursor](#mouse-and-cursor) · [Gamepads](#gamepads) ·
    [Dropped files](#dropped-files) · [Raw input](#raw-input)
  - [Files and saves](#files-and-saves) · [Audio](#audio)
  - [Textures and images](#textures-and-images) · [Drawing](#drawing) · [Shapes](#shapes) ·
    [Vector paths and SVG](#vector-paths-and-svg) · [Drawing textures](#drawing-textures) · [Video playback](#video-playback) ·
    [Text](#text) · [Math (LaTeX)](#math-latex) · [Draw state](#draw-state) · [Views and cameras](#views-and-cameras)
  - [3D](#3d): [cameras](#3d-cameras) · [scenes and environments](#scenes-and-environments) · [lights](#lights) ·
    [meshes](#meshes) · [materials](#materials) · [drawing](#3d-drawing) · [models](#models) · [debug lines](#debug-lines)
  - [Physics 2D drawing](#physics-2d-drawing)
- [The UI](#the-ui)
- [The other headers ek.h brings in](#the-other-headers-ekh-brings-in)
- [Environment variables](#environment-variables)
- [For agents: running without a person](#for-agents-running-without-a-person)

## Your first game

A game is a folder with a `main.c` that includes `ek.h` and exports three functions:

```c
#include "ek.h"

typedef struct {
  ek_vec2_t pos;
  ek_texture_t ship;
} game_t;

void *ek_game_init(ek_t *e) {
  if (!ek_window_open(e, 1280, 720, "my game")) return NULL; // NULL: the engine stops
  game_t *g = EK_PUSH(ek_arena(e), game_t);                  // zeroed memory that lives as long as the game
  g->pos = (ek_vec2_t){ 640, 360 };
  g->ship = ek_texture_load(e, "ship.png");                  // from the packaged data folder
  return g;                                                  // comes back to every frame
}

void ek_game_frame(ek_t *e, void *state) {
  game_t *g = state;
  f32 dt = ek_frame_dt(e);
  ek_vec2_t stick = ek_pad_stick(e, EK_PAD_ANY, EK_PAD_STICK_LEFT);
  g->pos.x += (stick.x + (f32)ek_key_down(e, EK_KEY_D) - (f32)ek_key_down(e, EK_KEY_A)) * 400 * dt;
  g->pos.y += (stick.y + (f32)ek_key_down(e, EK_KEY_S) - (f32)ek_key_down(e, EK_KEY_W)) * 400 * dt;
  if (ek_key_pressed(e, EK_KEY_ESCAPE)) ek_quit(e);

  ek_draw_begin(e);
  ek_clear(e, EK_COLOR(18, 20, 28, 255));
  ek_draw_texture(e, g->ship, g->pos, EK_WHITE);
  ek_draw_textf(e, (ek_vec2_t){ 20, 20 }, 20, EK_WHITE, "fps {}", sp_fmt_float(ek_fps(e)));
  ek_draw_end(e);
}

void ek_game_shutdown(ek_t *e, void *state) { (void)e; (void)state; }
```

Next to the game, a `build.c` says what to build (the [builder's guide](ek/builder/README.md) has every option):

```c
#include "ek/builder/ek_build_engine.c"

int main(int argc, char **argv) {
  ek_build_t *b = ek_build_start(argc, argv);
  ek_build_game(b, &(ek_build_game_t){ .name = "mygame", .dir = "game" });
  return ek_build_finish(b);
}
```

```
mygame/
  build.c
  ek/            a copy of this repository's ek/ folder
  game/
    main.c
    data/        copied as it is: ek_texture_load(e, "ship.png") reads game/data/ship.png
    assets/      cooked at build time (glTF -> .ekmodel)
```

```sh
clang build.c -o build
./build run -verification    # develop with sanitizers on: they catch the bugs C hides
./build run -hot             # hot reload: save main.c and the running game picks up the change
./build run -web             # the same game in the browser
./build -release             # optimised, for players
```

The samples in [`samples/`](samples) are small games of this shape: each shows one part of the engine. Start
from the one closest to what you are making (`./build list` names them).

## The rules

These shape every call in the API. A program that follows them runs the same on every platform, on any number of
cores, and replays exactly.

**One context.** Every call takes the `ek_t *e` the engine hands to your three functions. There are no globals:
keep your state in the struct `ek_game_init` returns.

**Lanes.** A frame runs on every core ("lanes"). `ek_game_init`, `ek_game_frame` and `ek_game_shutdown` run on
lane 0 while the other lanes wait, so game code needs no locks. To spread work over all cores, give it to them:

```c
static void update_particle(void *ctx, u64 i) { particles_t *p = ctx; /* ...move p->items[i], draw it... */ }
...
ek_lane_assist(update_particle, &g->particles, g->particles.count); // returns when every item is done
```

Calls marked **any lane** in this guide may be called from those tasks (most draws, input reads); calls marked
**lane 0** only from your three functions. Draws from several lanes still land in the order your program issued
them: the picture is the same on 1 or 64 cores.

**Arenas.** Memory comes from arenas, never `malloc`. `ek_arena(e)` is the game's own, alive until shutdown (and
across hot reloads). `EK_PUSH(arena, T)` and `EK_PUSH_ARRAY(arena, T, n)` return zeroed memory. Functions that
allocate take the arena to allocate from. For temporaries, use a scratch arena:

```c
ek_temp_t t = ek_scratch_begin(NULL);  // NULL, or the arena your caller passed you (so the two don't collide)
u8 *buf = EK_PUSH_ARRAY(t.arena, u8, 4096);
...
ek_temp_end(t);                        // everything pushed since begin is gone
```

**Handles.** Engine objects (textures, sounds, fonts, meshes...) are small structs holding a `u32`: `{0}` is "none".
A call that fails returns the zero handle and logs why; calls given a zero or stale handle do nothing. Don't keep
pointers into engine data across frames: keep handles.

**Zero is the default.** Every config struct is valid zeroed, and `_pro` functions take one, so you set only the
fields you care about: `ek_texture_load_pro(e, "tiles.png", &(ek_texture_config_t){ .wrap = EK_WRAP_REPEAT })`.
Each feature has a plain call with the common arguments and at most one `_pro` that takes everything.

**Units.** Draw coordinates are pixels of the target from its top left, y down: the canvas's pixels when the game
has a canvas, the window's otherwise. Window requests (sizes, positions) are logical units, scaled by the display's
content scale; what the window reports about itself is pixels. Angles are degrees in `ek.h` (radians in the math
header). Colours are sRGB with straight alpha (`EK_COLOR(r, g, b, a)`, `EK_WHITE`, `EK_BLACK`).

**Time.** All time is game time: `ek_frame_dt`, `ek_time`. Read input only through `ek.h` and time only through
these, and a recorded session (`EK_RECORD`) replays exactly: same pixels, same sound.

**Strings.** Text is UTF-8. Long-lived strings are `sp_str_t` (pointer and length: `sp_str_lit("hello")`, or
`(sp_str_t){ .data = s, .len = n }`); most simple calls take a `const char *` too. Formatting uses `sp_fmt` with every argument
wrapped: `ek_draw_textf(e, pos, 16, EK_WHITE, "{} hp, {} s", sp_fmt_int(hp), sp_fmt_float(t))`. Logging:
`EK_LOG(EK_LOG_INFO, "game", "level {} loaded", sp_fmt_int(n))`.

**Errors are values.** Calls that can fail return `ek_err_t` (`EK_OK`, `EK_ERR_NOT_FOUND`, `EK_ERR_IO`,
`EK_ERR_UNSUPPORTED`...), a zero handle, or `false`. `EK_ASSERT` is only for programmer mistakes.

## Recipes

**Pixel art on a fixed resolution:**

```c
ek_window_open_pro(e, &(ek_window_config_t){ .title = "tiny", .width = 1280, .height = 720,
                                              .canvas_width = 320, .canvas_height = 180 }); // integer scaling, letterboxed
```

**A camera that follows the player, and a HUD over it:**

```c
ek_camera2d_t cam = { .target = g->player, .offset = { 160, 90 }, .zoom = 1 };
ek_draw_begin(e);
EK_CAMERA(e, &cam) { draw_world(e, g); }                  // world coordinates
ek_draw_text(e, "score 120", (ek_vec2_t){ 4, 4 }, 8, EK_WHITE); // screen coordinates
ek_draw_end(e);
```

**Sprite sheets, sorted by depth:**

```c
ek_rect_t frame = { 16 * (f32)(anim_frame), 0, facing_left ? -16 : 16, 16 }; // a negative width flips
EK_DEPTH(e, pos.y) ek_draw_texture_rect(e, g->sheet, frame, (ek_rect_t){ pos.x, pos.y, 16, 16 }, EK_WHITE);
```

**Sound:**

```c
g->jump = ek_sound_load(e, "jump.wav");                                    // init
g->music = ek_sound_load_pro(e, "music.ogg", &(ek_sound_desc_t){ .stream = true });
ek_sound_play_pro(e, g->music, &(ek_play_t){ .loop = true, .fade_in = 2 });
...
if (ek_key_pressed(e, EK_KEY_SPACE)) ek_sound_play(e, g->jump);           // frame
```

**A save game:**

```c
// at start
g->load = ek_save_read(e, "progress");
// every frame until it's done
if (ek_request_status(e, g->load) == EK_REQUEST_DONE) {
  sp_mem_slice_t bytes;
  if (ek_request_take(e, g->load, ek_arena(e), &bytes) == EK_OK && bytes.len == sizeof(g->progress))
    sp_mem_copy(&g->progress, bytes.data, sizeof(g->progress)); // dest, source, size
  g->load = (ek_request_t){0};
}
// when it changes: fire and forget, the write lands atomically
ek_request_free(e, ek_save_write(e, "progress", &g->progress, sizeof(g->progress)));
```

**A debug panel** (between `ek_draw_begin` and `ek_draw_end`):

```c
ek_ui_t *ui = ek_ui(e);
EK_UI_WINDOW(ui, "Debug", .pos = { 12, 12 }, .width = 300) {
  ek_ui_labelf(ui, "fps {}", sp_fmt_float(ek_fps(e)));
  ek_ui_slider(ui, sp_str_lit("Speed"), &g->speed, 0, 1000);
  ek_ui_checkbox(ui, sp_str_lit("God mode"), &g->god);
  if (ek_ui_button(ui, sp_str_lit("Reset")).clicked) reset(g);
}
if (!ek_ui_wants_mouse(ui)) { /* the click is the game's */ }
```

**A 3D scene:**

```c
// init
g->cam = (ek_camera3d_t){ .position = { 0, 2, 6 }, .target = { 0, 0.5f, 0 } };
g->torus = ek_mesh_torus(e, 0.6f, 0.25f, 0, 0);
g->gold = ek_material_create(e, &(ek_material_config_t){ .color = EK_COLOR(255, 200, 80, 255), .metallic = 1, .roughness = 0.3f });
// frame
ek_camera3d_orbit(e, &g->cam); // drag to turn, wheel to zoom
ek_draw_begin(e);
EK_CAMERA_3D(e, &g->cam) {
  ek_light_directional(e, (ek_vec3_t){ -0.4f, -1, -0.3f }, EK_WHITE, 3, true);
  ek_draw_plane(e, (ek_vec3_t){ 0, 0, 0 }, (ek_vec2_t){ 20, 20 }, EK_COLOR(90, 90, 100, 255));
  ek_draw_mesh(e, g->torus, g->gold, ek_mat4_translate((ek_vec3_t){ 0, 1, 0 }));
}
ek_draw_text(e, "drag to orbit", (ek_vec2_t){ 20, 20 }, 20, EK_WHITE); // 2D after the scene draws over it
ek_draw_end(e);
```

**2D physics** (y up, meters; `ek/physics/2d/ek_phys2d.h`):

```c
// init
g->world = ek_phys2d_world_create(ek_arena_create(256ull << 20), &(ek_phys2d_world_desc_t){0}); // gravity (0, -10)
ek_phys2d_body_h ground = ek_phys2d_body_create(g->world, &(ek_phys2d_body_desc_t){ .position = { 0, -1 } });
ek_phys2d_polygon_t floor = ek_phys2d_poly_box(20, 1);
ek_phys2d_shape_create_polygon(g->world, ground, NULL, &floor);
g->box = ek_phys2d_body_create(g->world, &(ek_phys2d_body_desc_t){ .type = EK_PHYS_DYNAMIC, .position = { 0, 8 } });
ek_phys2d_polygon_t box = ek_phys2d_poly_square(0.5f);
ek_phys2d_shape_create_polygon(g->world, g->box, NULL, &box);
// frame
for (u32 n = ek_fixed_steps(e, &g->clock, 60); n; n--) ek_phys2d_world_step(g->world, g->clock.step, 4);
ek_draw_begin(e);
ek_phys2d_debug_draw_ek(e, g->world, &(ek_phys2d_draw_config_t){ .origin = { 640, 600 }, .scale = 40 });
ek_draw_end(e);
```

## API reference

Every declaration in `ek/ek.h`, in its order. "Lane 0" and "any lane" are explained under [the rules](#the-rules).

### The game and the window

| Declaration | What it does |
| ----------- | ------------ |
| `void *ek_game_init(ek_t *e)` | **You write it.** Opens the window, loads, returns the game's state (NULL stops the engine). Lane 0. |
| `void ek_game_frame(ek_t *e, void *state)` | **You write it.** One frame: read input, update, draw. Lane 0. |
| `void ek_game_shutdown(ek_t *e, void *state)` | **You write it.** Last chance to save. Lane 0. |
| `ek_game_before_reload` / `ek_game_after_reload` | Optional, same arguments: called around a code reload in `-hot` builds. |
| `bool ek_window_open(e, width, height, title)` | Opens a decorated, fixed-size window and starts the GPU. False (with a log) on failure. |
| `bool ek_window_open_pro(e, const ek_window_config_t *)` | Every option: `resizable`, min/max sizes, `centered`, position, `fullscreen`, `maximized`, `undecorated`, `transparent`, `always_on_top`, `present` mode, and a canvas (`canvas_width`, `canvas_height`, `canvas_scale`, `canvas_bars`). Options a platform can't honour log a warning. |

`ek_present_t`: `EK_PRESENT_VSYNC` (default), `EK_PRESENT_LOW_LATENCY` (no tearing, newest frame each refresh),
`EK_PRESENT_IMMEDIATE` (may tear). `ek_canvas_scale_t`: `EK_CANVAS_INTEGER` (pixel-perfect, the default with a
size), `EK_CANVAS_FIT`, `EK_CANVAS_STRETCH`.

### Time

| Declaration | What it does |
| ----------- | ------------ |
| `f32 ek_frame_dt(e)` | Seconds since the last frame, at most 0.25 (a breakpoint doesn't jump the game). |
| `f64 ek_time(e)` | Seconds of game time since the first frame. |
| `u64 ek_frame_index(e)` | 0 on the first `ek_game_frame`. |
| `f32 ek_fps(e)` | Frames per second over the last 64 frames. |
| `ek_arena_t *ek_arena(e)` | The game's persistent arena (survives hot reloads). |
| `void ek_quit(e)` | Stop after this frame. |
| `bool ek_quit_requested(e)` | Call it every frame to take over the close button: true when the user asked to quit; then call `ek_quit` when ready. |
| `bool ek_hot_reloaded(e)` | True on the first frame after a code reload (`-hot`). |
| `u32 ek_hot_reload_count(e)` | Code reloads since launch. |
| `void ek_frame_set_target(e, hz)` | At most `hz` frames a second (0: no limit). |
| `f32 ek_frame_target(e)` | The current target; 0: none. |
| `u32 ek_fixed_steps(e, ek_fixed_clock_t *, hz)` | Fixed-timestep simulation: how many steps of `1/hz` to run this frame; `clock->alpha` says how far into the next one the frame is (for interpolated drawing). Runs at most 8 steps after a stall. |
| `void ek_frame_wait_events(e, timeout_seconds)` | Above 0: each frame first sleeps until input arrives or the timeout passes (tools that use no CPU while idle). Desktop. |
| `ek_rng_t *ek_rng(e)` | The engine's random generator, seeded from `EK_SEED` (0 when unset). Lane 0. |
| `s32 ek_random(e, lo, hi)` | A number in `[lo, hi]` from it. Wide code uses `ek_hash_rand(seed, index)` instead. |

### The machine

Outside game time: replays see today's values. Show them, don't simulate with them.

| Declaration | What it does |
| ----------- | ------------ |
| `ek_date_t ek_date_now(e)` | Local date and time: year, month, day, weekday, hour, minute, second, `utc_offset`, `unix_ms`. Any lane. |
| `bool ek_system(e, ek_system_t *out)` | Host, OS, cores, uptime, memory, swap, CPU times (total and per core), this process's memory and CPU. Linux and Windows; elsewhere false with only cores set. A few times a second at most. |
| `ek_stats_t ek_stats(e)` | The engine's numbers for the last frame: `game_ms`, `ui_ms`, `ui_boxes`, `sprites`, `batches`, `meshes`, `meshes_drawn`, `draws3d`, `render_ms`, `prepare3d_ms`, `lanes`. |

### The canvas and the window

| Declaration | What it does |
| ----------- | ------------ |
| `u32 ek_screen_width(e)` / `ek_screen_height(e)` | The window's client area in pixels. |
| `u32 ek_canvas_width(e)` / `ek_canvas_height(e)` | Where drawing goes by default: the canvas's size, or the window's. |
| `void ek_canvas_set(e, width, height, scale)` | Changes the canvas (`0, 0, EK_CANVAS_DEFAULT`: none). Lane 0, outside `ek_draw_begin`/`end`. |
| `void ek_canvas_bars(e, color)` | The letterbox bars' colour. Lane 0. |
| `ek_window_t ek_window(e)` | `width`, `height` (pixels), `scale` (content scale: size UI and text by it), `resized` (this frame), `focused`, `mouse_inside`, `minimized`, `maximized`, `fullscreen`. |
| `void ek_window_set_title(e, title)` | Requests to the window manager (lane 0); the result shows in `ek_window` later. |
| `void ek_window_set_size(e, width, height)` | Logical units. |
| `void ek_window_set_size_limits(e, min_w, min_h, max_w, max_h)` | Logical units, 0: none. Resizable windows. |
| `void ek_window_set_fullscreen(e, bool)` | Borderless, covering the monitor. |
| `void ek_window_maximize(e)` / `ek_window_minimize(e)` / `ek_window_restore(e)` | |
| `void ek_window_set_present(e, ek_present_t)` | Vsync, low latency or immediate. |
| `ek_vec2_t ek_window_position(e)` | The client area's top left on the desktop, logical; (0, 0) where the system won't say (web, Wayland). |
| `void ek_window_set_position(e, x, y)` | |
| `void ek_window_set_icon(e, rgba, width, height)` | RGBA rows, 64x64 or larger; NULL: the default. Sets the page's icon on the web. |
| `void ek_window_set_opacity(e, opacity)` | 0..1 (X11 needs a compositor). |
| `void ek_window_focus(e)` | Ask to come to the front. |
| `bool ek_window_drag(e)` | In the frame the button went down on your own title bar or panel: the window manager moves the window until the button comes up (floating tools, undecorated windows). False where it can't (web, replays). |
| `bool ek_window_set_input_region(e, rects, count)` | Where the window takes the mouse (draw coordinates, up to 16 rects); elsewhere clicks go through to what's under it. NULL: the whole window. Wayland and X11 (XFixes). |

### Monitors and the desktop

| Declaration | What it does |
| ----------- | ------------ |
| `u32 ek_monitor_count(e)` | Monitors, read when the window opens and when they change. Any lane. |
| `ek_monitor_t ek_monitor(e, index)` | Name, desktop rect, work area, scale, refresh rate, primary. Logical units. |
| `bool ek_monitors_changed(e)` | This frame: plugged, unplugged or rearranged. |
| `u32 ek_window_monitor(e)` | The monitor holding most of the window. Lane 0. |
| `bool ek_open_url(e, url)` | Opens http, https or mailto links in the default program. Lane 0. |
| `bool ek_offer_file(e, name, data, size)` | Web: the browser downloads the file. False on desktop (write it with `ek_fs_write`). |

### Screenshots and video capture

| Declaration | What it does |
| ----------- | ------------ |
| `void ek_screenshot(e, path)` | Saves this frame as a PNG once it renders (desktop). Lane 0. |
| `bool ek_capture_start(e, path, const ek_capture_t *opts)` | Records every frame and its sound into `.mp4` (H.264 + AAC), `.mov` (H.264 + PCM) or `.y4m`, live, without stalling the game. `opts`: `quality` 1..100, `speed` 1..10, `no_audio`; may be NULL. Lane 0. |
| `void ek_capture_stop(e)` | Finishes the movie (also done at exit). |
| `bool ek_capturing(e)` | |
| `ek_capture_stats_t ek_capture_stats(e)` | Frames encoded and dropped, audio frames, seconds, size, live, hardware encoding. |

Offline, frame-exact capture of a replay: `EK_REPLAY=run.ekin EK_CAPTURE=run.mp4 out/linux/mygame`.

### Keyboard and text

A snapshot taken before `ek_game_frame`, the same on every lane. "Pressed" and "released" mean during this frame;
a tap inside one frame reads as both. Keys are physical positions named after the US layout (`EK_KEY_A`,
`EK_KEY_SPACE`, `EK_KEY_ESCAPE`, `EK_KEY_LEFT`, `EK_KEY_F1`...): WASD stays WASD on AZERTY.

| Declaration | What it does |
| ----------- | ------------ |
| `bool ek_key_down(e, key)` | Held at the end of the frame. Any lane. |
| `bool ek_key_pressed(e, key)` / `ek_key_released(e, key)` | Went down / up this frame. |
| `bool ek_key_repeated(e, key)` | Pressed or auto-repeated: menus, text cursors. |
| `u32 ek_key_presses(e, key)` | Presses this frame (2 for a double tap inside one frame). |
| `u32 ek_mods(e)` | `EK_MOD_SHIFT`, `_CTRL`, `_ALT`, `_SUPER`, `_CAPS_LOCK`, `_NUM_LOCK` bits held at the end of the frame. |
| `const char *ek_key_label(e, key)` | What the key types in the current layout, for prompts ("press W" shows "Z" on AZERTY). Lane 0. |
| `sp_str_t ek_text_input(e)` | What was typed this frame, UTF-8, after the layout and IME: use it for text fields, keys for controls. Lane 0. |
| `void ek_text_input_start(e, ek_rect_t field)` | Turns text input on (it starts on), with the field's rect for the IME's candidate window. |
| `void ek_text_input_stop(e)` | Off where nothing takes text: no IME latency, phones hide their keyboard. |
| `bool ek_text_input_active(e)` | |

### Mouse and cursor

| Declaration | What it does |
| ----------- | ------------ |
| `bool ek_mouse_down(e, button)` / `ek_mouse_pressed` / `ek_mouse_released` | `EK_MOUSE_LEFT`, `EK_MOUSE_RIGHT`, `EK_MOUSE_MIDDLE`... |
| `ek_vec2_t ek_mouse_pos(e)` | In draw coordinates (canvas pixels with a canvas). |
| `ek_vec2_t ek_mouse_screen(e)` | Always window pixels. |
| `ek_vec2_t ek_mouse_delta(e)` | Motion this frame; raw device motion in relative mode. |
| `ek_vec2_t ek_mouse_wheel(e)` | Notches this frame: +y away from the user, +x right. |
| `void ek_cursor_set(e, ek_cursor_t)` | `EK_CURSOR_ARROW`, `_TEXT`, `_CROSSHAIR`, `_HAND`, `_RESIZE_EW`, `_RESIZE_NS`, `_RESIZE_NWSE`, `_RESIZE_NESW`, `_RESIZE_ALL`, `_NOT_ALLOWED`, `_WAIT`. Lane 0. |
| `void ek_cursor_show(e, bool)` | |
| `void ek_mouse_set_relative(e, bool)` | Hides and confines the cursor; `ek_mouse_delta` reports unaccelerated motion (mouse look). |

### Gamepads

Up to 8 slots. A pad keeps its slot while connected and gets it back when it reconnects. `EK_PAD_ANY` as the slot
means any connected pad: single-player games need no slots. Buttons are positional: `EK_PAD_SOUTH` is A on Xbox
and Cross on PlayStation.

| Declaration | What it does |
| ----------- | ------------ |
| `bool ek_pad_connected(e, slot)` | |
| `ek_pad_kind_t ek_pad_kind(e, slot)` | `EK_PAD_KIND_XBOX`, `_PS4`, `_PS5`, `_SWITCH`, `_GENERIC`, `_UNKNOWN`. |
| `const char *ek_pad_name(e, slot)` | "DualSense Wireless Controller"; "" when empty. Lane 0. |
| `bool ek_pad_down(e, slot, button)` / `ek_pad_pressed` / `ek_pad_released` | |
| `f32 ek_pad_axis(e, slot, axis)` | A raw axis (sticks -1..1, triggers 0..1). |
| `ek_vec2_t ek_pad_stick(e, slot, EK_PAD_STICK_LEFT or _RIGHT)` | With a radial deadzone (15%), rescaled to still reach 1. +y down. |
| `void ek_pad_rumble(e, slot, low, high, seconds)` | Heavy and buzzy motors 0..1, for seconds of game time (0: until the next call). Lane 0. |
| `void ek_pad_light(e, slot, color)` | The pad's light bar, where it has one. |

### Dropped files

| Declaration | What it does |
| ----------- | ------------ |
| `u32 ek_dropped_count(e)` | Files dropped on the window this frame. |
| `sp_str_t ek_dropped_path(e, index)` | Its path (desktop) or name (web). |
| `ek_vec2_t ek_dropped_pos(e, index)` | Where it landed, draw coordinates. |
| `bool ek_dropped_read(e, index, arena, sp_mem_slice_t *out)` | Its bytes, into the arena. |

### Raw input

| Declaration | What it does |
| ----------- | ------------ |
| `const ek_input_t *ek_input(e)` | The whole snapshot. Valid until the next frame. |
| `ek_events_t ek_events(e)` | This frame's events in order (for text editing and anything that cares about order within a frame). |

### Files and saves

A game sees three places: **packaged data** (read-only: `data/` next to the executable, preloaded on the web),
**saves** (the user's data directory; IndexedDB on the web) and, on desktop only, **the file system**. Paths use `/`
everywhere; `ek_path_*` (`base/ek_path.h`) splits and joins them.

| Declaration | What it does |
| ----------- | ------------ |
| `ek_err_t ek_data_read(e, arena, path, sp_mem_slice_t *out)` | Reads packaged data now. Any lane on desktop, lane 0 on the web. |
| `void ek_save_set_app(e, org, app)` | Saves go to `<org>/<app>` under the OS's data folder. Before the first save request. |
| `ek_request_t ek_save_write(e, name, data, size)` | Writes a save in the background, atomically (a crash leaves the old or the new one). Copies `data` now. |
| `ek_request_t ek_save_read(e, name)` | `EK_ERR_NOT_FOUND` when there is none. |
| `ek_request_t ek_save_delete(e, name)` | |
| `ek_request_t ek_save_list(e)` | Take the result with `ek_request_take_list`. |
| `ek_request_t ek_data_request(e, path)` | Packaged data, read in the background. |
| `ek_request_status_t ek_request_status(e, r)` | `EK_REQUEST_NONE`, `_PENDING`, `_DONE`, `_FAILED`. |
| `ek_err_t ek_request_error(e, r)` | Why it failed. |
| `ek_err_t ek_request_take(e, r, arena, sp_mem_slice_t *out)` | A finished request's bytes, copied into the arena; frees the request. `EK_ERR_BUSY` while pending. |
| `ek_err_t ek_request_take_list(e, r, arena, ek_file_info_t **out, u32 *count)` | A finished save list: name, size, time of each. |
| `void ek_request_free(e, r)` | Gives the request back; a pending write still lands ("fire and forget"). |
| `bool ek_fs_available(e)` | True on desktop. Elsewhere every `ek_fs_*` call returns `EK_ERR_UNSUPPORTED`. |
| `ek_err_t ek_fs_read(e, arena, path, out)` | The OS's paths, synchronously, any lane: for mods, editors and tools. |
| `ek_err_t ek_fs_write(e, path, data, size)` | Atomic replace. |
| `ek_err_t ek_fs_delete(e, path)` | A file or an empty directory. |
| `ek_err_t ek_fs_rename(e, from, to)` / `ek_fs_copy(e, from, to)` | |
| `ek_err_t ek_fs_make_dir(e, path)` | And its parents. |
| `ek_err_t ek_fs_info(e, path, ek_file_info_t *out)` | Size, time, whether it is a directory. |
| `ek_err_t ek_fs_list(e, arena, dir, ek_file_info_t **out, u32 *count)` | |
| `ek_err_t ek_fs_working_dir(e, arena, sp_str_t *out)` | |
| `ek_err_t ek_fs_known_dir(e, arena, dir, sp_str_t *out)` | The user's folders: `EK_DIR_HOME`, `_DESKTOP`, `_DOCUMENTS`, `_DOWNLOADS`, `_MUSIC`, `_PICTURES`, `_VIDEOS` (not created: `ek_fs_make_dir` before writing). |

Save names are plain file names (no folders, no leading dot). Up to 64 requests run at once; a request that can't
start returns the null request with status `FAILED`.

### Audio

Sounds play on voices, voices on buses, buses into the master. A mixer on its own thread does the work: these calls
(lane 0) queue commands, and a frame's commands reach it together, so sounds started in one frame start together.
Formats: WAV, QOA, Ogg Vorbis and MP3. Loading decodes the whole sound; streamed sounds decode as they play (music).

| Declaration | What it does |
| ----------- | ------------ |
| `ek_sound_t ek_sound_load(e, path)` | From packaged data. |
| `ek_sound_t ek_sound_load_pro(e, path, const ek_sound_desc_t *)` | `.stream = true`: decode while playing. |
| `ek_sound_t ek_sound_load_memory(e, data, size, desc)` | A file already in memory (copied). |
| `ek_sound_t ek_sound_create(e, frames, count, channels, rate)` | From samples you made: interleaved floats -1..1 (copied). |
| `void ek_sound_unload(e, sound)` | Voices playing it stop. |
| `ek_sound_info_t ek_sound_info(e, sound)` | Frames, rate, channels, seconds, streamed. |
| `sp_mem_slice_t ek_sound_encode(e, arena, sound, how)` | The sound as a WAV, QOA or MP3 file's bytes (`ek_audio_encode_t`; NULL: WAV). |
| `sp_mem_slice_t ek_audio_encode(e, arena, frames, count, channels, rate, how)` | The same from your own samples. |
| `ek_voice_t ek_sound_play(e, sound)` | Fire and forget is fine. 0 when too many play. |
| `ek_voice_t ek_sound_play_pro(e, sound, const ek_play_t *)` | `volume`, `pan`, `pitch`, `loop`, `paused`, `bus`, `start`, `fade_in`, `loop_start`/`loop_end`, `at` (an exact `ek_audio_clock` frame), `priority`. |
| `void ek_voice_stop(e, voice)` / `ek_voice_pause` / `ek_voice_resume` | Changes ramp over a few milliseconds: no clicks. |
| `void ek_voice_set_volume(e, voice, volume)` | |
| `void ek_voice_fade(e, voice, volume, seconds)` | |
| `void ek_voice_fade_out(e, voice, seconds)` | Then stops. |
| `void ek_voice_set_pan(e, voice, pan)` / `ek_voice_set_pitch` / `ek_voice_set_loop` | |
| `void ek_voice_seek(e, voice, seconds)` | |
| `bool ek_voice_playing(e, voice)` / `ek_voice_paused(e, voice)` | |
| `f32 ek_voice_time(e, voice)` | Seconds into its sound. |
| `ek_bus_t ek_bus_create(e, parent)` | A group of voices (music, effects, UI) feeding `parent` (0: the master). |
| `void ek_bus_destroy(e, bus)` | Its voices and children move to the master. |
| `void ek_bus_set_volume(e, bus, volume)` / `ek_bus_fade(e, bus, volume, seconds)` / `ek_bus_set_mute(e, bus, bool)` | |
| `void ek_bus_set_lowpass(e, bus, hz)` | Muffled (under water, behind a door); 0: off. |
| `void ek_bus_set_effect(e, bus, fn, user)` | Your own `ek_audio_fn_t` processing the bus in place on the audio thread. |
| `void ek_bus_set_fx(e, bus, ek_fx_t *)` | A chain of ready-made effects (equaliser, reverb, delay...; `audio/ek_dsp.h`). |
| `void ek_audio_set_volume(e, volume)` / `f32 ek_audio_volume(e)` | The master volume. |
| `ek_voice_t ek_audio_play_fn(e, fn, user, play)` | A generator voice: `fn` fills blocks on the audio thread (procedural sound). Share state through atomics or rings. |
| `ek_voice_t ek_synth_play(e, ek_synth_t *, play)` | The built-in synthesizer as a voice (`ek_synth_create` in `audio/ek_dsp.h`). |
| `ek_stream_t ek_stream_create(e, channels, rate, frames)` | A ring your game writes samples into each frame (emulators). |
| `u32 ek_stream_space(e, stream)` / `u32 ek_stream_write(e, stream, frames, count)` | |
| `ek_voice_t ek_stream_play(e, stream, play)` / `void ek_stream_destroy(e, stream)` | |
| `bool ek_audio_ready(e)` | A device (maybe the null one) runs. |
| `u32 ek_audio_rate(e)` | Frames per second (48000). |
| `u64 ek_audio_clock(e)` | Frames mixed since the device opened: schedule exact starts from it (`ek_play_t.at`). |
| `ek_vec2_t ek_audio_peak(e)` | The loudest sample, left and right, of the last mix (meters). |
| `bool ek_mic_start(e, channels)` | The microphone (the default input), 1 or 2 channels at `ek_audio_rate`, on its own thread. PipeWire, then ALSA; elsewhere and headless the null input (silence). Lane 0. |
| `bool ek_mic_start_pro(e, const ek_mic_desc_t *)` | `channels`, `device` (an id from `ek_mic_devices`). |
| `void ek_mic_stop(e)` | |
| `u32 ek_mic_devices(e, ek_mic_device_t *out, max)` | The inputs there are: `id`, `name`, `is_default`. Takes milliseconds: not every frame. |
| `u32 ek_mic_read(e, frames, max)` | Takes what it heard (about 5 s are kept): read every frame. Returns frames taken. |
| `ek_mic_info_t ek_mic_info(e)` | `open`, `backend`, `rate`, `channels`, `frames` read, `waiting`, `dropped`, `peak`. |

### Textures and images

Textures load from packaged data: PNG, JPEG, BMP, TGA, GIF (first frame), PSD, PIC, PNM. Lane 0, outside
`ek_draw_begin`/`end`.

| Declaration | What it does |
| ----------- | ------------ |
| `ek_texture_t ek_texture_load(e, path)` | Linear filtering, clamped edges. |
| `ek_texture_t ek_texture_load_pro(e, path, const ek_texture_config_t *)` | `mipmaps`, `linear` (data maps, not colour), `filter` (`EK_FILTER_NEAREST` for pixel art), `wrap` (`EK_WRAP_REPEAT`, `_MIRROR`). |
| `ek_texture_t ek_texture_create(e, width, height, rgba)` | From pixels (NULL: transparent). |
| `ek_texture_t ek_texture_create_pro(e, width, height, rgba, config)` | |
| `bool ek_texture_update(e, texture, rgba)` | The whole texture; waits for the GPU. |
| `bool ek_texture_update_rect(e, texture, image, rect)` | Only the rect that changed; inside a frame it goes with the frame, without waiting. |
| `void ek_texture_set_filter(e, texture, filter)` / `ek_texture_set_wrap(e, texture, wrap)` | |
| `u32 ek_texture_width(e, texture)` / `ek_texture_height(e, texture)` | |
| `void ek_texture_unload(e, texture)` | |
| `ek_texture_t ek_render_target_create(e, width, height)` | A texture views can draw into (`ek_view_t.target`), then drawn like any other. |
| `ek_image_t ek_image_load(e, arena, path)` | A picture on the CPU (`image/ek_image.h`: make, edit, draw on, save). |
| `ek_texture_t ek_texture_from_image(e, image, config)` | |
| `ek_readback_t ek_texture_read(e, texture)` | Asks for a texture's pixels back from the GPU (`{0}`: the window's). Takes a few frames. |
| `ek_request_status_t ek_readback_status(e, r)` | |
| `bool ek_readback_take(e, r, arena, ek_image_t *out)` | Once `DONE`. |
| `void ek_readback_free(e, r)` | |
| `void ek_image_fill_shape(scratch, target, shape, position, paint)` | A vector shape filled into an image. |
| `void ek_image_stroke_shape(scratch, target, shape, position, width, paint)` | Its outline. |
| `bool ek_image_draw_text(e, scratch, target, text, position, style, paint)` | Text drawn into an image. |

### Drawing

Calls record, they don't draw: the engine renders after `ek_game_frame` returns. Between begin and end any lane may
draw. The frame clears to black unless `ek_clear` says otherwise.

| Declaration | What it does |
| ----------- | ------------ |
| `void ek_draw_begin(e)` | Starts the frame's drawing. Lane 0. |
| `void ek_draw_end(e)` | Ends it (the UI lays out and draws here). Lane 0. |
| `void ek_clear(e, color)` | The current target's clear colour. |
| `void ek_draw_rect(e, rect, color)` | |
| `void ek_draw_quad(e, a, b, c, d, color)` | Any convex quad, corners in order. |
| `void ek_draw_pixel(e, position, color)` | A 1x1 rect at the target's pixel. |

### Shapes

Drawn from distances evaluated per pixel: exact edges at any size, zoom or rotation, antialiased. Each plain call
has a `_pro` twin that takes an `ek_shape_style_t` instead of the colour: `color`, `outline` (width: outline only),
`softness` (soft shadows, glows), `radius`/`radii[4]` (rounded corners), `gradient` (`LINEAR`, `RADIAL`, `CORNERS`)
with `color2`, `corner_colors` and `angle`, `rotation` about `origin`, `cap` and `join` for lines, `miter_limit`,
`dash`, `gap`, `dash_offset` (marching ants), `even_odd`, and `texture` with `src` (rounded images). Angles are
degrees, clockwise on screen from +x.

| Declaration | What it does |
| ----------- | ------------ |
| `void ek_draw_rect_pro(e, rect, style)` | Rounded, outlined, gradient, rotated, textured rects. |
| `void ek_draw_blur(e, rect, radius, corner_radius)` | Frosted glass: what's drawn under the rect so far, blurred. Costly: a handful a frame. |
| `void ek_draw_blur_pro(e, rect, radius, radii[4])` | Per-corner radii. |
| `void ek_draw_circle(e, center, radius, color)` / `_pro` | |
| `void ek_draw_ellipse(e, center, radii, color)` / `_pro` | |
| `void ek_draw_ring(e, center, inner, outer, start, end, color)` / `_pro` | Rings, arcs and pies (inner 0); `end - start >= 360`: whole. |
| `void ek_draw_triangle(e, a, b, c, color)` / `_pro` | |
| `void ek_draw_ngon(e, center, sides, radius, color)` / `_pro` | A regular polygon. |
| `void ek_draw_polygon(e, points, count, color)` / `_pro` | Any polygon, concave or self-crossing, filled exactly. |
| `void ek_draw_line(e, a, b, thick, color)` / `_pro` | Caps and dashes with `_pro`. |
| `void ek_draw_arrow(e, from, to, thick, color)` | A head at `to`. |
| `void ek_draw_lines(e, points, count, thick, color)` | A polyline: round joins, every pixel covered once (translucent ones stay even). |
| `void ek_draw_lines_pro(e, points, count, thick, closed, style)` | |
| `void ek_draw_spline(e, kind, points, count, thick, color)` / `_pro` | `EK_SPLINE_LINEAR`, `_BASIS` (B-spline), `_CATMULL_ROM`, `_BEZIER_QUADRATIC`, `_BEZIER_CUBIC` (`base/ek_math.h` evaluates them too). |
| `bool ek_draw_antialias(e, bool on)` | Hard edges when off (pixel art). Returns the previous value; `EK_ANTIALIAS(e, false) { ... }` scopes it. |

### Vector paths and SVG

| Declaration | What it does |
| ----------- | ------------ |
| `void ek_draw_shape(e, const ek_shape_t *, position, color)` | A path you built (`ek_shape_make`, `ek_shape_move`, `ek_shape_line`, `ek_shape_cubic`, `ek_shape_svg_path`... in `vector/ek_vector.h`), filled exactly. |
| `void ek_draw_shape_pro(e, shape, position, scale, style)` | Scaled, rotated, outlined, with every style field. |
| `void ek_draw_shape_morph(e, from, to, t, style)` | A morph between any two shapes at `t` 0..1 (shape, text, math, projected mesh). |
| `ek_svg_t ek_svg_load(e, path)` | An SVG image (paths, basic shapes, groups, transforms, gradients, strokes), built once into GPU memory. Lane 0. |
| `ek_svg_t ek_svg_load_memory(e, sp_str_t text)` | |
| `void ek_svg_unload(e, svg)` | |
| `ek_vec2_t ek_svg_size(e, svg)` | Its width and height (or viewBox). |
| `const ek_svg_doc_t *ek_svg_doc(e, svg)` | The parsed document: hit tests, effects. |
| `void ek_draw_svg(e, svg, dst, tint)` | Fitted into `dst`, aspect kept, centred. |
| `void ek_draw_svg_pro(e, svg, dst, origin, rotation, tint)` | |

### Drawing textures

Tinted (`EK_WHITE`: as they are). `src` is in texture pixels; a negative width or height flips it.

| Declaration | What it does |
| ----------- | ------------ |
| `void ek_draw_texture(e, texture, position, tint)` | At its own size. |
| `void ek_draw_texture_rect(e, texture, src, dst, tint)` | Part of it into a rect: sprite sheets. |
| `void ek_draw_texture_pro(e, texture, src, dst, origin, rotation, tint)` | `dst.x, dst.y` place `origin` (a point in dst's pixels); turns about it. |
| `void ek_draw_nine_patch(e, texture, margin, dst, tint)` | Corners keep their size while edges and middle stretch: panels, speech bubbles. |
| `void ek_draw_nine_patch_pro(e, texture, const ek_nine_patch_t *, dst, tint)` | Per-side margins, `src`, `scale`, `tile`, `hollow`. |

### Video playback

`.mpg` files (MPEG-1 video, MP2 sound), on every platform including the web, synced to the audio clock. Lane 0 for
loading and control; `ek_draw_video` from any lane.

| Declaration | What it does |
| ----------- | ------------ |
| `ek_video_t ek_video_load(e, path)` / `ek_video_load_memory(e, data, size)` | |
| `void ek_video_unload(e, video)` | |
| `void ek_video_play(e, video, loop)` / `ek_video_pause` / `ek_video_resume` / `ek_video_stop` | |
| `void ek_video_seek(e, video, seconds)` / `ek_video_set_volume(e, video, volume)` | |
| `ek_video_info_t ek_video_info(e, video)` | Size, fps, duration, time, playing, paused, looping, ended, audio. |
| `ek_texture_t ek_video_texture(e, video)` | The current frame as a texture (for the UI, shapes, 3D materials). |
| `void ek_draw_video(e, video, dst, tint)` | |

### Text

UTF-8, shaped (kerning, ligatures, Arabic, Indic, mixed directions), drawn from any lane. Built-in fonts load with
the window (`EK_FONT_SANS`, `EK_FONT_SANS_BOLD`, `EK_FONT_MONO`, `EK_FONT_PIXEL`). `size` is the em in target
pixels; text is placed by the top left of its first line's box. Font calls: lane 0, outside `ek_draw_begin`/`end`.

| Declaration | What it does |
| ----------- | ------------ |
| `ek_font_t ek_font_load(e, path)` | A TrueType or OpenType file from packaged data (trusted files only). |
| `ek_font_t ek_font_builtin(e, which)` | |
| `bool ek_font_add_fallback(e, font, fallback)` | Glyphs `font` lacks come from `fallback` (up to 7): other scripts, emoji. |
| `void ek_font_unload(e, font)` | |
| `void ek_draw_text(e, text, position, size, color)` | |
| `void ek_draw_textf(e, position, size, color, fmt, ...)` | Formatted with `sp_fmt`. |
| `void ek_draw_text_pro(e, sp_str_t text, position, const ek_text_style_t *)` | `font`, `size`, `color`, `align`, `wrap` width, `line_spacing`, `letter_spacing`, `method` (`ATLAS`, `SLUG` exact curves, `SDF`, `MTSDF`), `rotation`, `origin`, `weight`, `outline` + `outline_color`, `softness`, `shadow` + `shadow_color` + `shadow_softness`, `contrast`, OpenType `features` ("tnum, -liga"). |
| `ek_vec2_t ek_measure_text(e, text, style)` | The size of its box. |
| `bool ek_shape_add_text(e, shape, text, position, style)` | Text's outlines added to a shape (morphs, write-in, hit tests). |
| `ek_shape_t ek_shape_from_text(e, arena, text, position, style)` | A new shape of the text. |

### Math (LaTeX)

LaTeX math typeset with TeX's rules in Latin Modern Math, drawn as exact curves.

| Declaration | What it does |
| ----------- | ------------ |
| `void ek_draw_latex(e, tex, position, size, color)` | `ek_draw_latex(e, "e^{i\\pi} + 1 = 0", pos, 40, EK_WHITE)`. |
| `void ek_draw_latex_pro(e, tex, position, const ek_latex_style_t *)` | `font`, `size`, `color`, `inline_style`, `method`. |
| `ek_font_t ek_font_math(e)` | Latin Modern Math. |
| `ek_latex_layout_t ek_latex_layout(e, arena, tex, style)` | Lay out once, draw many times. |
| `ek_vec2_t ek_measure_math(e, tex, style)` | |
| `void ek_draw_latex_layout(e, layout, position, style)` | |
| `bool ek_shape_add_math(e, shape, layout, position, style)` / `ek_shape_t ek_shape_from_math(e, arena, tex, position, style)` | A formula as a shape. |
| `void ek_draw_latex_morph(e, from, to, position, style, t, kind)` | Morph between formulas at `t`: `EK_MORPH_MATCH` (matching parts glide; tag parts with `\ek{key}`), `EK_MORPH_REPLACE`, `EK_MORPH_WRITE`. |

### Draw state

Applies to this lane's following draws and returns the previous value. Order within a target: layer (higher on
top), then depth (higher on top: `depth = y` sorts a top-down scene), then call order. The scope macros set and
restore around a block (don't leave the block with `break` or `return`).

| Declaration | What it does |
| ----------- | ------------ |
| `s32 ek_draw_layer(e, layer)` | -128..127. `EK_LAYER(e, 1) { ... }`. |
| `f32 ek_draw_depth(e, depth)` | `EK_DEPTH(e, y) { ... }`. |
| `ek_blend_t ek_draw_blend(e, blend)` | `EK_BLEND_ALPHA`, `_ADD` (light), `_MULTIPLY` (shade), `_OPAQUE`. `EK_BLEND(e, EK_BLEND_ADD) { ... }`. |
| `ek_clip_t ek_draw_clip(e, clip)` | Draw only inside a rect (target pixels). `EK_CLIP(e, rect) { ... }`. |

### Views and cameras

A view says where the following draws go and through which camera, until `ek_view_end` (views nest). Lane 0.

| Declaration | What it does |
| ----------- | ------------ |
| `void ek_view_begin(e, const ek_view_t *)` | `target` (a render target; 0: the default), `screen` (window pixels over the canvas), `camera` (2D), `camera3d` and `scene` (a 3D view), `viewport` (split screens), `clear` + `clear_color`. |
| `void ek_view_end(e)` | |
| `EK_VIEW(e, .field = ...) { }` | A view around a block. |
| `EK_CAMERA(e, &camera2d) { }` | Draws through a 2D camera (`ek_camera2d_t`: `target`, `offset`, `rotation`, `zoom`). |
| `EK_CAMERA_3D(e, &camera3d) { }` | A 3D scene through this camera. |

### 3D

Right-handed, +Y up, cameras look down -Z (glTF's convention); angles in degrees. A view with a 3D camera is a
scene. Its picture sorts with the 2D draws of its target like one of them: 2D drawn before it lies under it, 2D
after it (a HUD) goes over it. Meshes draw lit (metallic-roughness materials), with shadows, 4x MSAA and tonemapping.

#### 3D cameras

| Declaration | What it does |
| ----------- | ------------ |
| `ek_camera3d_t` | `position`, `target`, `up`, `fov` (degrees; orthographic: view height), `z_near`, `z_far`, `projection`. Zeroed: at the origin looking down -Z. |
| `ek_mat4_t ek_camera3d_view(camera)` / `ek_camera3d_projection(camera, aspect)` | Its matrices. |
| `ek_ray_t ek_camera3d_ray(e, camera, point)` | The ray through a point (from `ek_mouse_pos`): picking with `ek_ray_*`. |
| `bool ek_camera3d_to_screen(e, camera, world, ek_vec2_t *out)` | Where a world point lands; false behind the camera (name tags over heads). |
| `void ek_camera3d_orbit(e, camera)` | A ready-made orbit camera: drag to turn, right-drag to pan, wheel to zoom, right stick. Lane 0. |
| `void ek_camera3d_fly(e, camera, speed)` | A fly camera: right button to look, WASD, Q/E, shift; pad sticks. |

#### Scenes and environments

`ek_scene3d_t` (in `ek_view_t.scene`; zeroed is fine): `ambient_sky`, `ambient_ground`, `exposure`,
`shadow_distance`, `shadow_size`, `shadow_cascades`, `no_msaa`, `render_scale`, `environment`,
`environment_intensity`, `sky` (draw the environment as the background), `sky_blur`. Up to 8 3D views a frame.

| Declaration | What it does |
| ----------- | ------------ |
| `ek_environment_t ek_environment_sky(e, const ek_sky_t *)` | Image-based lighting from a procedural sky (`sun_direction`, colours, intensity, size). Baked once. Lane 0. |
| `ek_environment_t ek_environment_load(e, path)` | From an equirect `.hdr` photo (Poly Haven's HDRIs). |
| `void ek_environment_unload(e, environment)` | |

#### Lights

Inside a scene, lane 0, up to 64 a scene. Keep the sun as a directional light for its shadows even with an
environment.

| Declaration | What it does |
| ----------- | ------------ |
| `void ek_light_directional(e, direction, color, intensity, shadows)` | The sun: `shadows` casts cascaded shadow maps. |
| `void ek_light_point(e, position, color, intensity, range)` | |
| `void ek_light_spot(e, position, direction, color, intensity, range, angle)` | `angle`: degrees across the cone. |
| `void ek_light_pro(e, const ek_light_t *)` | Every option, including `softness` and shadows for spot and point lights. |

#### Meshes

Geometry on the GPU. Lane 0, from `ek_game_init` or `ek_game_frame` (creating waits for the GPU: load time, not
every frame). Detail arguments of 0 take a default.

| Declaration | What it does |
| ----------- | ------------ |
| `ek_mesh_t ek_mesh_create(e, const ek_mesh_data_t *)` | Positions, optional normals (else smooth ones), uvs, colours, indices (`render/ek_mesh.h`). |
| `ek_mesh_cube(e, w, h, d)`, `ek_mesh_plane(e, w, d, xdiv, zdiv)`, `ek_mesh_sphere(e, radius, rings, slices)`, `ek_mesh_cylinder(e, radius, height, slices)`, `ek_mesh_cone(e, radius, height, slices)`, `ek_mesh_torus(e, radius, tube, rings, sides)`, `ek_mesh_capsule(e, radius, height, rings, slices)`, `ek_mesh_disk(e, radius, sides)`, `ek_mesh_triangle(e, a, b, c)` | Procedural shapes, centred on the origin. |
| `ek_aabb_t ek_mesh_bounds(e, mesh)` | |
| `bool ek_mesh_update(e, mesh, data)` | |
| `void ek_mesh_unload(e, mesh)` | |
| `ek_shape_t ek_shape_from_mesh(arena, mesh_data, mvp, viewport)` | A mesh's silhouette as a 2D shape (3D-to-2D morphs). |
| `ek_mesh_data_t ek_mesh_data_from_shape(arena, shape, world_scale, depth)` | A 2D shape (text and formulas too) triangulated and extruded. |
| `ek_mesh_t ek_mesh_from_shape(e, shape, world_scale, depth)` | The same, on the GPU (`depth` 0: flat, double-sided). |

#### Materials

| Declaration | What it does |
| ----------- | ------------ |
| `ek_material_t ek_material_create(e, const ek_material_config_t *)` | glTF metallic-roughness: `color`, `texture`, `metallic`, `roughness`, `metal_rough_texture`, `normal_texture` + `normal_scale`, `occlusion_texture` + `occlusion_strength`, `emissive` + `emissive_texture` + `emissive_strength`, `alpha` (`OPAQUE`, `MASK` + `alpha_cutoff`, `BLEND`), `transmission` + `ior` + `thickness` + `transmission_texture` (glass), `double_sided`, `unlit`. Zeroed: white rough plastic. Lane 0. |
| `void ek_material_update(e, material, config)` | |
| `void ek_material_unload(e, material)` | |

#### 3D drawing

Inside a scene, from any lane. Draws of the same mesh batch into instanced draw calls.

| Declaration | What it does |
| ----------- | ------------ |
| `void ek_draw_mesh(e, mesh, material, ek_mat4_t transform)` | `transform`: model to world (`ek_mat4_translate`, `ek_mat4_rotate`, `ek_mat4_mul`, `ek_transform_to_mat4`). |
| `void ek_draw_mesh_pro(e, mesh, material, transform, tint, flags)` | `EK_MESH_NO_SHADOW`. |
| `ek_draw_cube(e, center, size, color)`, `ek_draw_sphere(e, center, radius, color)`, `ek_draw_cylinder(e, a, b, radius, color)`, `ek_draw_cone(e, base, apex, radius, color)`, `ek_draw_capsule(e, a, b, radius, color)`, `ek_draw_plane(e, center, size, color)` | Shapes in one call, default material in a colour. |
| `ek_draw_triangle_3d(e, a, b, c, color)`, `ek_draw_quad_3d(e, a, b, c, d, color)`, `ek_draw_circle_3d(e, center, normal, radius, color)`, `ek_draw_ring_3d(e, center, normal, inner, outer, color)` | Flat shapes lit on both faces. |
| `void ek_draw_billboard(e, texture, position, size, tint)` | A texture standing in the scene facing the camera (unlit, no shadows). |
| `void ek_draw_billboard_pro(e, texture, src, position, up, size, origin, rotation, tint)` | `up` non-zero: turns about that axis only (trees, lamp posts). |

#### Models

glTF scenes cooked for ek: put `.gltf`/`.glb` files in your game's `assets/` folder and the builder cooks them into
`.ekmodel` files in its data. Load on lane 0 outside `ek_draw_begin`/`end`; draw from any lane inside a 3D view. No
skins or animations yet.

| Declaration | What it does |
| ----------- | ------------ |
| `ek_model_t ek_model_load(e, path)` | Meshes, materials with every map, images, the node tree. |
| `void ek_model_unload(e, model)` | |
| `ek_aabb_t ek_model_bounds(e, model)` | Model space. |
| `void ek_draw_model(e, model, transform)` | |
| `void ek_draw_model_pro(e, model, transform, tint, flags)` | |

#### Debug lines

Unlit lines a fixed number of pixels wide, inside a scene, any lane.

| Declaration | What it does |
| ----------- | ------------ |
| `void ek_debug_line(e, a, b, color)` | Hidden by what's in front. |
| `void ek_debug_line_pro(e, a, b, color, width, on_top)` | |
| `void ek_debug_box(e, ek_aabb_t, color)` / `ek_debug_box_transform(e, transform, color)` | |
| `void ek_debug_circle(e, center, normal, radius, color)` / `ek_debug_sphere(e, center, radius, color)` | |
| `void ek_debug_grid(e, lines, spacing, color)` | On XZ around the origin. |
| `void ek_debug_axes(e, transform, size)` | X red, Y green, Z blue. |
| `void ek_debug_frustum(e, view_projection, color)` | |
| `void ek_debug_arrow(e, from, to, color)` | |

### Physics 2D drawing

The physics engine itself is `ek/physics/2d/ek_phys2d.h` (see [below](#the-other-headers-ekh-brings-in)); `ek.h`
adds the bridge to the renderer. Physics is y-up meters; the screen is y-down pixels. Builds with `-DEK_NO_PHYSICS`
leave it out.

| Declaration | What it does |
| ----------- | ------------ |
| `void ek_phys2d_debug_draw_ek(e, world, const ek_phys2d_draw_config_t *)` | Draws the world: `origin` (screen pixel of `world_center`), `scale` (pixels per meter, 0: 32), `force_scale`, `joint_scale`, `flags` (`EK_PHYS_DRAW_SHAPES`, `_JOINTS`, `_BOUNDS`, `_MASS`, `_CONTACTS`...). |
| `void ek_phys2d_enable_profiling(e, world, bool)` | Per-step timings (`ek_phys2d_world_profile`). |
| `ek_vec2_t ek_phys2d_world_to_screen(world_pt, cfg)` / `ek_phys2d_screen_to_world(screen_pt, cfg)` | With the same config: mouse picking. |

## The UI

`ek/ui/ek_ui.h`, included by `ek.h`. Immediate-mode code with a retained cache: every frame you build a tree of
boxes; boxes with the same key find last frame's state (hover animations, scroll, focus, open popups, text being
edited). Widgets return an `ek_ui_signal_t`: `hovered`, `pressed`, `down`, `released`, `clicked`, `double_clicked`,
`right_clicked`, `focused`, `changed`, `drag`, `mouse`. Mouse, keyboard,
gamepad and touch all drive it. Units are logical pixels times the UI's scale. Use it on lane 0 between
`ek_draw_begin` and `ek_draw_end`; it draws over everything at window pixels when `ek_draw_end` runs. Strings are
copied: temporaries are fine. Samples 16, 17, 20 and 21 show nearly all of it.

| Area | Functions |
| ---- | --------- |
| Start | `ek_ui(e)` (this frame's UI), `ek_ui_set_scale`, `ek_ui_scale`, `ek_ui_wants_mouse` / `_keyboard` / `_gamepad` (the UI took this input: don't act on it in the game), `ek_ui_set_gamepad_nav`, `ek_ui_cancel_used` |
| Look | `ek_ui_theme_dark`, `ek_ui_theme_light`, `ek_ui_set_theme`, `ek_ui_theme`, `ek_ui_theme_push` / `_pop` (`EK_UI_THEME(ui, &theme) { }`), the theme's `skin` (an `ek_ui_skin_fn` that may draw any box kind itself), `ek_ui_draw_default`, `ek_ui_mix`, `ek_ui_tone_color` |
| Boxes and layout | `ek_ui_box_begin` / `_end` (`EK_UI_BOX`, `EK_UI_ROW`, `EK_UI_COLUMN`), sizes `EK_UI_FIT`, `EK_UI_GROW`, `EK_UI_FIXED(px)`, `EK_UI_PERCENT(p)`, padding `EK_UI_PAD`, `EK_UI_PAD_XY`; `ek_ui_text_box`, `ek_ui_signal`, `ek_ui_box_state`, `ek_ui_box_desc`, `ek_ui_key`, `ek_ui_last`, `ek_ui_animate`, `ek_ui_scroll_to`, `ek_ui_parent_push` / `_pop` (`EK_UI_PARENT`), `ek_ui_disabled_push` / `_pop` (`EK_UI_DISABLED_IF`), `ek_ui_spacer`, `ek_ui_space`, `ek_ui_separator` |
| Text | `ek_ui_label`, `ek_ui_labelf`, `ek_ui_label_pro`, `ek_ui_text_weak`, `ek_ui_text_colored`, `ek_ui_heading`, `ek_ui_title`, `ek_ui_latex` |
| Widgets | `ek_ui_button`, `ek_ui_button_accent`, `ek_ui_button_icon`, `ek_ui_checkbox`, `ek_ui_toggle`, `ek_ui_radio`, `ek_ui_slider`, `ek_ui_drag_f32`, `ek_ui_drag_s32`, `ek_ui_stepper`, `ek_ui_text_field`, `ek_ui_text_area`, `ek_ui_dropdown`, `ek_ui_color`, `ek_ui_segmented` (`_pro`), `ek_ui_chip`, `ek_ui_rating`, `ek_ui_calendar`, `ek_ui_selectable` (`_icon`), `ek_ui_progress`, `ek_ui_progress_ring`, `ek_ui_spinner`, `ek_ui_image`, `ek_ui_icon`, `ek_ui_tooltip` |
| App controls | `ek_ui_card_begin` / `_end` (`EK_UI_CARD`), `ek_ui_metric`, `ek_ui_badge` (`_pro`), `ek_ui_avatar`, `ek_ui_nav_item`, `ek_ui_alert`, `ek_ui_toast`, `ek_ui_palette_open` + `ek_ui_palette` (a command palette) |
| Charts | `ek_ui_line_chart`, `ek_ui_bar_chart`, `ek_ui_sparkline`, `ek_ui_donut`, `ek_ui_chart_color` |
| Structure | `ek_ui_collapsing`, `ek_ui_tree_node` + `ek_ui_tree_signal` + `ek_ui_tree_pop`, `ek_ui_list_begin` / `_end`, `ek_ui_scroll_begin` / `_end`, `ek_ui_tab_bar_begin`, `ek_ui_tab`, `ek_ui_tab_end`, `ek_ui_tab_bar_end`, `ek_ui_form_begin` / `_end` and `ek_ui_form_row_begin` / `_end` (`EK_UI_FORM`, `EK_UI_FORM_ROW`: labels in one column, controls in another) |
| Tables | `ek_ui_table_begin` (columns, sorting), `ek_ui_table_sort`, `ek_ui_table_rows` (only the rows in view are built: a million rows is fine), `ek_ui_table_row`, `ek_ui_table_cell`, `ek_ui_table_show_row`, `ek_ui_table_end` |
| Popups and menus | `ek_ui_popup_open`, `ek_ui_popup_is_open`, `ek_ui_popup_begin` / `_end`, `ek_ui_popup_close`, `ek_ui_context_begin` / `_end` (right-click menus), `ek_ui_modal_begin` / `_end`, `ek_ui_menu_bar_begin` / `_end` (`EK_UI_MENU_BAR`), `ek_ui_menu_begin` / `_end`, `ek_ui_menu_item` |
| Windows and docking | `ek_ui_window_begin` / `_end` (`EK_UI_WINDOW(ui, "Title", .pos, .width, .height, .resizable, .open, .icon) { }`), `ek_ui_dockspace`, `ek_ui_dockspace_empty`, `ek_ui_dock_window`, `ek_ui_window_show`, `ek_ui_windows_save` / `_load` (the arrangement as text, for a save) |
| Keyboard and focus | `ek_ui_set_keyboard` (the on-screen keyboard for touch and gamepads), `ek_ui_keyboard_open`, `ek_ui_set_focus` |
| Files | `ek_ui_file_dialog_open`, `ek_ui_file_dialog` (desktop) |

The UI core also runs without the engine (`ek_ui_create`, `ek_ui_frame_begin`, `ek_ui_frame_end`,
`ek_ui_draw_items`, the clipboard and IME calls): tests drive it with scripted input.

## The other headers ek.h brings in

`ek.h` includes these, so a game can call them directly. Most are pure (no engine context): they take arenas and
values, and work from any lane.

| Header | What is in it |
| ------ | ------------- |
| `base/ek_base.h` | Integer and float types (`u8`..`u64`, `s32`, `f32`, `f64`, `c8`), `ek_err_t`, `EK_ASSERT`, `EK_LOG`, `EK_MEM_COPY/SET/ZERO`, `ek_mul_ok`, arenas: `ek_arena_create`, `ek_arena_clear`, `EK_PUSH`, `EK_PUSH_ARRAY`, `ek_temp_t`; sp.h's strings (`sp_str_t`, `sp_str_lit`) and formatting (`sp_fmt_*`) |
| `base/ek_math.h` | Vectors (`ek_vec2_t`, `ek_vec3_t`, `ek_vec4_t`), `ek_rect_t`, `ek_color_t` and colour constants, matrices (`ek_mat4_translate`, `_rotate`, `_scale`, `_mul`, `_look_at`, `_perspective`, `_invert`...), quaternions, transforms, AABBs and rays (`ek_ray_*` hit tests), 2D cameras (`ek_camera2d_t`), splines (`ek_spline_t`), curves, affine transforms, `ek_sinf`/`ek_cosf` and other math that is the same on every platform |
| `base/ek_lane.h` | `ek_lane_assist(fn, ctx, count)` (spread work over every core), `ek_lane_idx`, `ek_lane_count`, `ek_lane_range`, `ek_lane_sync`, `ek_lane_can_assist`, `ek_scratch_begin`/`ek_temp_end` |
| `base/ek_random.h` | `ek_rng_t` (PCG32): `ek_rng_seed`, `ek_rng_u32`, `ek_rng_f32`, `ek_rng_range`, `ek_rng_range_f32`, `ek_rng_chance`, `ek_rng_shuffle`, `ek_rng_sample`; stateless `ek_hash_rand(seed, index)`, `ek_hash_rand_f32` for wide code |
| `base/ek_hash.h`, `base/ek_base64.h`, `base/ek_deflate.h` | `ek_crc32`, `ek_adler32`, `ek_md5`, `ek_sha1`, `ek_sha256` (and streaming `_begin`/`_update`/`_end`), `ek_hex`; base64; DEFLATE, zlib and gzip |
| `base/ek_path.h` | Pure path helpers: `ek_path_join`, `_parent`, `_name`, `_stem`, `_ext`, `_has_ext`, `_normalize`, `_is_absolute`, `_is_portable_name` |
| `base/ek_sort.h` | Stable radix sorts of 64-bit keys (`ek_sort_bits`), with an optional value moved along |
| `input/ek_input.h` | `ek_key_t`, `ek_mouse_button_t`, `ek_pad_button_t`, `ek_pad_axis_t`, the input snapshot and event types |
| `audio/ek_audio.h`, `audio/ek_dsp.h` | `ek_audio_fn_t`, `ek_audio_encode_t`; the DSP kit: oscillators (`ek_osc_next`), noise, envelopes (`ek_adsr_*`), filters (`ek_biquad_*`, `ek_svf_*`), delay lines, `ek_note_hz`, `ek_db_gain`, effect chains (`ek_fx_create`, `ek_fx_set`), the synthesizer (`ek_synth_create`, `ek_synth_set`, `ek_synth_note_on`/`_off`, `ek_synth_bend`, `ek_synth_preset`), `ek_fft`, `ek_spectrum` |
| `image/ek_image.h` | CPU images (`ek_image_t`, RGBA8 in an arena): `ek_image_decode`/`_encode` (PNG, JPEG, BMP, QOI, GIF), `ek_image_make`, `_checker`, `_gradient`, `_noise`, `_at`, `_set`, `_sample`, `_copy`, `_flip`, `_turn`, `_resize`, `_adjust`, `_replace`, `_draw`, `_fill_rect`, `_stroke`, `_blur`, `_sharpen`, `_convolve`, `_outline`, `_normal_map`, `_field`, `_palette`, `_quantize` (dithering), `_select` (magic wand), `_pack` (sprite sheets), `_diff` |
| `render/ek_mesh.h` | `ek_mesh_data_t` and CPU mesh helpers: `ek_mesh_gen_*` (the procedural shapes as data), `ek_mesh_smooth_normals`, `ek_mesh_tangents`, `ek_mesh_data_bounds`, `ek_mesh_from_polygons`, mesh morphs (`ek_mesh_morph_make`, `_eval`) |
| `vector/ek_vector.h` | Paths: `ek_shape_make`, `_move`, `_line`, `_quad`, `_cubic`, `_arc`, `_arc_to`, `_close`, `_rect`, `_circle`, `_ellipse`, `_polygon`, `_svg_path` (SVG path data), `_transform`, `_contains`, `_flatten`; morphs (`ek_morph_make`, `ek_morph_shape`); outlines that draw themselves in (`ek_shape_partial`); the SVG parser (`ek_svg_parse`) |
| `text/latex/ek_latex.h` | The LaTeX parser and layout types (`ek_latex_layout_t`) |
| `anim/ek_anim.h` | Easings (`ek_ease(EK_EASE_OUT_BACK, t)`, 23 curves), tweens (`ek_tween`, `ek_tween2`, `ek_tween_color`, `ek_tween_arc`) and timelines rebuilt every frame from the time (`ek_timeline`, `_play`, `_wait`, `_together`, `_then`, `_lagged`, `_end`): animations that scrub, replay and capture exactly |
| `physics/2d/ek_phys2d.h` | 2D rigid-body physics, a port of Box2D, deterministic on any lane count: worlds (`ek_phys2d_world_create`, `_step`), bodies (`ek_phys2d_body_create`, static, kinematic, dynamic; position, rotation, velocity, forces, impulses), shapes (circles, capsules, segments, polygons `ek_phys2d_poly_box`, chains; friction, restitution, density, filters, sensors), joints (distance, revolute, prismatic, wheel, weld, motor, mover, filter, motion lock...), events (contacts, sensors, hits) and queries (ray casts, shape casts, overlaps). Sample 29 has a demo of each |

## Environment variables

They change how any ek program runs, without rebuilding. On the web, pass them as the page's query
(`?EK_LANES=1`); the automation ones are desktop only for now.

| Variable | Values | Effect |
| -------- | ------ | ------ |
| `EK_GPU` | `discrete`, `integrated`, or part of a device name | which GPU to use |
| `EK_WINDOWING` | `x11`, `wayland` | which Linux window system (default: Wayland where available) |
| `EK_LIBDECOR` | `0` | Wayland: ek draws its own title bar instead of loading libdecor |
| `EK_LANES` | `1` to `64` | how many lanes (default: cores minus one) |
| `EK_QUIT_AFTER` | frame count | quit after that many frames |
| `EK_PERF` | any value | log fps and per-phase times every 2 seconds |
| `EK_FPS` | frames per second | a frame target (pacing headless runs, or a slow machine) |
| `EK_VSYNC` | `0` | present immediately (may tear) |
| `EK_BINDLESS` | `0` | Vulkan: bind textures 8 at a time, as on WebGPU |
| `EK_PRESENT_WAIT` | `0` | let frames queue as deep as the driver likes |
| `EK_SHADER_STATS` | `1` | Vulkan: log the driver's statistics for every pipeline |
| `EK_SEED` | number | the seed of `ek_rng` / `ek_random` (replays need the recording's) |
| `EK_RECORD` | path | write every frame's input and dt as an input script |
| `EK_REPLAY` | path | play an input script instead of the keyboard and mouse; quits after its last frame |
| `EK_REPLAY_THEN` | `live` | after the replay, hand over to the real keyboard and mouse |
| `EK_SCREENSHOT` | `frame:path[,frame:path]` | PNGs after those frames render |
| `EK_SAVE_DIR` | path | saves go there instead of the user's data directory |
| `EK_HEADLESS` | `1` | hidden window, offscreen rendering, no vsync, silent audio |
| `EK_AUDIO` | `pipewire`, `alsa`, `wasapi`, `web`, `null` | which audio backend opens |
| `EK_AUDIO_DUMP` | path | no device: mix offline, frame by frame, into a WAV written at exit |
| `EK_CAPTURE` | path (`.mp4`, `.mov`, `.y4m`) | capture the run (or a replay) to a video file |
| `EK_CAPTURE_SIZE` | `WxH` | the window size for `EK_CAPTURE` (even numbers) |

## For agents: running without a person

An ek program can be driven, watched and checked with no window and no one at the keyboard. This is how to test
a change to a game or a sample:

```sh
./build -verification mygame                                           # sanitizers on
EK_HEADLESS=1 EK_QUIT_AFTER=120 out/linux-verification/mygame           # runs 120 frames; exit status 0 is a pass
EK_HEADLESS=1 EK_SCREENSHOT=60:out/shot.png EK_QUIT_AFTER=61 out/linux-verification/mygame   # then look at out/shot.png
EK_RECORD=out/session.ekin out/linux-verification/mygame                # a person plays once...
EK_HEADLESS=1 EK_REPLAY=out/session.ekin out/linux-verification/mygame  # ...and it replays exactly, forever
EK_HEADLESS=1 EK_REPLAY=out/session.ekin EK_AUDIO_DUMP=out/a.wav out/linux-verification/mygame # the sound, offline
EK_HEADLESS=1 EK_REPLAY=out/session.ekin EK_CAPTURE=out/run.mp4 out/linux-verification/mygame  # a video of it
```

Input scripts are text: one line per frame with its dt, window size and input, and `screenshot` lines; you can
write them by hand (`tests/automation/*.ekin` are examples, `ek/input/ek_input_script.h` is the format). Replays are
exact when the game reads time only through `ek_frame_dt`/`ek_time` and input and window size only through `ek.h`,
and draws its random numbers from a seeded `ek_rng_t`.

Good habits when writing code for ek:

- Build and test with `-verification`; a sanitizer report is a bug, even when the program looks fine.
- Check the header before calling: every declaration says which lane may call it and when (inside or outside
  `ek_draw_begin`/`end`).
- Keep state in the game's struct and memory in arenas; pass handles, not pointers, between frames.
- Prefer the plain call; reach for `_pro` and its zeroed config struct only for the fields you need.
- Run with `EK_LANES=1` and the default lane count: the pictures must match.
- `./build -windows` and `./build run -web` before calling a change portable.
