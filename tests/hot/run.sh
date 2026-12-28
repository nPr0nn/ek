#!/usr/bin/env bash
# End-to-end hot reload checks:
#   - the state's struct changing in the reload (EK_GAME_STATE): fields kept by name, a new one from the hook
#   - live code reload (.so on Linux, .dll + versioned .pdb on Windows/Wine)
#   - preserved void *state & GPU texture handles across reloads
#   - ek_game_before_reload / ek_game_after_reload hooks + ek_hot_reloaded/count
#   - audio-thread callback safety (ek_audio_play_fn detached cleanly before unload; TSan clean)
#   - live texture asset reload (including dimension change: 4x4 red -> 8x8 green PNG)
#   - live shader binary reload (.spv pipeline swap)
#   - Linux Clang -verification (ASan/UBSan + Vulkan validation), -tsan, -cc gcc, and Windows/Wine
set -uo pipefail
cd "$(dirname "$0")/../.."
TMP=$(mktemp -d)
trap '[[ ${EK_KEEP_TMP:-} ]] || rm -rf "$TMP"' EXIT
failed=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; failed=$((failed + 1)); fi; }

# Write a solid-color PNG (pure python3 stdlib: zlib + struct).
make_png() {
  python3 -I - "$1" "$2" "$3" "$4" "$5" "$6" <<'PY'
import sys, struct, zlib
path, w, h, r, g, b = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5]), int(sys.argv[6])
raw = b''.join(b'\x00' + bytes([r, g, b, 255]) * w for _ in range(h))
def chunk(tag, data):
    return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff)
ihdr = struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)
png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', ihdr) + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b'')
open(path, 'wb').write(png)
PY
}

write_guest() {
  local dir="$1" ver="$2" shot_prefix="$3"
  # v2's state: a field first (everything moves), another type for one, one renamed.
  local first="" step=u32 kept=kept_old kept_field="EK_FIELD(f64, kept_old)" first_field=""
  if [[ $ver == 2 ]]; then
    first="f64 added;" step=u64 kept=kept_new kept_field='EK_FIELD(f64, kept_new, .was = "kept_old")' first_field="EK_FIELD(f64, added),"
  fi
  mkdir -p "$dir/data"
  cat > "$dir/main.c" <<EOF
#include "ek.h"

typedef struct {
  ${first}
  u32 counter;
  u32 hooks_before;
  u32 hooks_after;
  u32 saw_reloaded;
  ${step} step;
  f64 ${kept};
  u32 wait_frames;
  f32 phase;
  ek_texture_t tex;
  ek_voice_t voice;
  u32 tex_w_init;
  u32 tex_w_now;
} hot_state_t;
EK_REFLECT(hot_state_t, ${first_field} EK_FIELD(u32, counter), EK_FIELD(u32, hooks_before), EK_FIELD(u32, hooks_after), EK_FIELD(u32, saw_reloaded),
           EK_FIELD(${step}, step), ${kept_field}, EK_FIELD(u32, wait_frames), EK_FIELD(f32, phase), EK_FIELD_RAW(tex), EK_FIELD_RAW(voice),
           EK_FIELD(u32, tex_w_init), EK_FIELD(u32, tex_w_now));

static void tone_cb(void *user, f32 *frames, u32 count, u32 rate) {
  hot_state_t *s = user;
  f32 step = 440.0f / (f32)(rate ? rate : 48000u);
  for (u32 i = 0; i < count; i++) {
    f32 v = ek_sinf(s->phase * 6.2831853f) * 0.05f;
    s->phase += step;
    if (s->phase >= 1.0f) s->phase -= 1.0f;
    frames[i * 2u] = v;
    frames[i * 2u + 1u] = v;
  }
}

void ek_game_before_reload(ek_t *e, void *state) {
  (void)e;
  hot_state_t *s = state;
  if (s) s->hooks_before++;
  EK_LOG(EK_LOG_INFO, "guest", "before_reload called (ver=${ver})");
}

void ek_game_after_reload(ek_t *e, void *state) {
  hot_state_t *s = state;
  if (!s) return;
  s->hooks_after++;
  s->voice = ek_audio_play_fn(e, tone_cb, s, &(ek_play_t){ .volume = 0.2f });
  EK_LOG(EK_LOG_INFO, "guest", "after_reload called (ver=${ver}, counter={})", sp_fmt_uint(s->counter));
}

void *ek_game_init(ek_t *e) {
  if (!ek_window_open(e, 320, 180, "hot_guest")) return NULL;
  hot_state_t *s = EK_PUSH(ek_arena(e), hot_state_t);
  s->counter = 10u;
  s->${kept} = 0.1;
  s->tex = ek_texture_load(e, "data/hot_guest/swatch.png");
  s->tex_w_init = ek_texture_width(e, s->tex);
  s->voice = ek_audio_play_fn(e, tone_cb, s, &(ek_play_t){ .volume = 0.2f });
  EK_LOG(EK_LOG_INFO, "guest", "init ver=${ver} tex_w={}", sp_fmt_uint(s->tex_w_init));
  return s;
}

void ek_game_frame(ek_t *e, void *state) {
  hot_state_t *s = state;
  if (!s) return;
  if (ek_hot_reloaded(e)) {
    s->saw_reloaded = ek_hot_reload_count(e);
    s->counter += 100u;
  }
  s->counter += ${ver}u;
  s->tex_w_now = ek_texture_width(e, s->tex);

  ek_draw_begin(e);
  ek_clear(e, ${ver} == 1 ? (ek_color_t){ 180, 30, 30, 255 } : (ek_color_t){ 30, 60, 200, 255 });
  ek_draw_texture_rect(e, s->tex, (ek_rect_t){0}, (ek_rect_t){ 20, 20, 120, 120 }, EK_WHITE);
  ek_draw_end(e);

  if (s->step == 0 && ek_frame_index(e) >= 4) {
    ek_screenshot(e, "${shot_prefix}/shot_a.png");
    s->step = 1;
  } else if (s->step == 1 && s->saw_reloaded >= 1) {
    ek_screenshot(e, "${shot_prefix}/shot_b.png");
    s->step = 2;
  } else if (s->step == 2 && s->tex_w_now == 8u) {
    ek_screenshot(e, "${shot_prefix}/shot_c.png");
    s->step = 3;
    s->wait_frames = 4;
  } else if (s->step == 3) {
    if (s->wait_frames > 0) s->wait_frames--;
    else {
      EK_LOG(EK_LOG_INFO, "guest", "done ver=${ver} counter={} before={} after={} reloaded={} tex_w={} kept={}",
             sp_fmt_uint(s->counter), sp_fmt_uint(s->hooks_before), sp_fmt_uint(s->hooks_after),
             sp_fmt_uint(s->saw_reloaded), sp_fmt_uint(s->tex_w_now), sp_fmt_cstr(s->${kept} == 0.1 ? "yes" : "no"));
      ek_quit(e);
    }
  }
}

void ek_game_shutdown(ek_t *e, void *state) {
  (void)e;
  (void)state;
  EK_LOG(EK_LOG_INFO, "guest", "shutdown ver=${ver}");
}

EK_GAME_STATE(hot_state_t);
EOF
}

build_v1_linux() {
  local label="$1" mode_flag="$2" out_dir="$3"
  local dir="$TMP/$label/hot_guest"
  rm -rf "$dir" "$out_dir"/hot_guest*.so "$out_dir"/hot_guest.hot "$out_dir"/obj/hot_guest* "$out_dir/data/hot_guest"
  write_guest "$dir" 1 "$dir"
  make_png "$dir/data/swatch.png" 4 4 240 20 20

  ./build -hot -ci $mode_flag "$dir" > "$TMP/build1_${label}.log" 2>&1
  local rc=$?
  check "$label: build v1 clean" "[[ $rc == 0 ]]"
}

live_reload_linux() {
  local label="$1" mode_flag="$2" out_dir="$3" extra_env="${4:-}" rc
  local dir="$TMP/$label/hot_guest"
  env $extra_env EK_LANES=2 EK_HOT_FILE="$out_dir/hot_guest.hot" EK_HEADLESS=1 EK_FPS=240 EK_QUIT_AFTER=15000 "$out_dir/ek_host" > "$TMP/run_${label}.log" 2>&1 &
  local pid=$!

  for _ in $(seq 300); do [[ -s "$dir/shot_a.png" ]] && break; sleep 0.05; done
  check "$label: v1 runs and captures shot A" "[[ -s $dir/shot_a.png ]]"

  write_guest "$dir" 2 "$dir"
  ./build -hot -ci $mode_flag "$dir" > "$TMP/build2_${label}.log" 2>&1
  rc=$?
  check "$label: live rebuild v2 clean" "[[ $rc == 0 ]]"

  for _ in $(seq 300); do [[ -s "$dir/shot_b.png" ]] && break; sleep 0.05; done
  check "$label: live code reload updates pixels (shot A != shot B)" "[[ -s $dir/shot_b.png ]] && ! cmp -s $dir/shot_a.png $dir/shot_b.png"

  sleep 0.05
  touch "$out_dir/data/shaders/sprite_bindless.spv" "$out_dir/data/shaders/sprite.spv" 2>/dev/null || true
  make_png "$dir/data/swatch.png" 8 8 20 220 40
  ./build -hot -ci $mode_flag "$dir" > "$TMP/build3_${label}.log" 2>&1

  for _ in $(seq 300); do kill -0 "$pid" 2>/dev/null || break; sleep 0.05; done
  kill "$pid" 2>/dev/null || true
  wait "$pid" 2>/dev/null || true

  check "$label: hooks, preserved state, texture resize reload, and clean exit" \
    "[[ -s $dir/shot_c.png ]] && ! cmp -s $dir/shot_b.png $dir/shot_c.png && grep -q 'before_reload called (ver=1)' $TMP/run_${label}.log && grep -q 'after_reload called (ver=2' $TMP/run_${label}.log && grep -q 'done ver=2 .*before=1 after=1 reloaded=1 tex_w=8 kept=yes' $TMP/run_${label}.log"
  check "$label: live shader + texture reload logged, zero errors/sanitizers/validation" \
    "grep -q 'reloaded data/shaders/sprite' $TMP/run_${label}.log && grep -q 'updated data/hot_guest/swatch.png' $TMP/run_${label}.log && ! grep -v 'forced disabled\|VK_LAYER_KHRONOS_validation is not installed' $TMP/run_${label}.log | grep -qiE 'error|validation|sanitizer|data race'"

  check "$label: the state's changed struct came over by name" "grep -q 'hot_state_t changed (.*): its fields came over by name' $TMP/run_${label}.log"

  rm -f "$out_dir"/hot_guest*.so "$out_dir"/hot_guest.hot "$out_dir"/obj/hot_guest*
  rm -rf "$out_dir/data/hot_guest"
}

build_v1_windows() {
  local dir="$TMP/windows/hot_guest" rc
  rm -rf "$dir" out/windows/hot_guest*.dll out/windows/hot_guest*.pdb out/windows/hot_guest.hot out/windows/obj/hot_guest* out/windows/data/hot_guest
  write_guest "$dir" 1 "Z:$dir"
  make_png "$dir/data/swatch.png" 4 4 240 20 20
  ./build -hot -windows -ci "$dir" > "$TMP/build1_win.log" 2>&1
  rc=$?
  check "windows: build v1 DLL + ek_host.exe clean" "[[ $rc == 0 && -f out/windows/ek_host.exe && -f out/windows/hot_guest_1.dll && -f out/windows/hot_guest_1.pdb ]]"
}

live_reload_windows() {
  local dir="$TMP/windows/hot_guest" rc wpid
  WINEPREFIX="$PWD/out/wineprefix" WINEDEBUG=-all EK_HOT_FILE="Z:$PWD/out/windows/hot_guest.hot" EK_HEADLESS=1 EK_FPS=240 EK_QUIT_AFTER=15000 \
    wine "$PWD/out/windows/ek_host.exe" > "$TMP/run_win.log" 2>&1 &
  wpid=$!
  for _ in $(seq 300); do [[ -s "$dir/shot_a.png" ]] && break; sleep 0.05; done
  check "windows/wine: v1 DLL loads and captures shot A" "[[ -s $dir/shot_a.png ]]"
  write_guest "$dir" 2 "Z:$dir"
  ./build -hot -windows -ci "$dir" > "$TMP/build2_win.log" 2>&1
  rc=$?
  check "windows/wine: live rebuild v2 DLL + PDB while v1 is loaded" "[[ $rc == 0 && -f out/windows/hot_guest_2.dll && -f out/windows/hot_guest_2.pdb ]]"
  for _ in $(seq 300); do [[ -s "$dir/shot_b.png" ]] && break; sleep 0.05; done
  make_png "$dir/data/swatch.png" 8 8 20 220 40
  ./build -hot -windows -ci "$dir" > "$TMP/build3_win.log" 2>&1
  for _ in $(seq 300); do kill -0 "$wpid" 2>/dev/null || break; sleep 0.05; done
  kill "$wpid" 2>/dev/null || true
  wait "$wpid" 2>/dev/null || true
  check "windows/wine: live DLL + texture reload succeeds cleanly" \
    "[[ -s $dir/shot_b.png && -s $dir/shot_c.png ]] && ! cmp -s $dir/shot_a.png $dir/shot_b.png && ! cmp -s $dir/shot_b.png $dir/shot_c.png && grep -q 'done ver=2 .*before=1 after=1 reloaded=1 tex_w=8 kept=yes' $TMP/run_win.log"
  rm -f out/windows/hot_guest*.dll out/windows/hot_guest*.pdb out/windows/hot_guest.hot out/windows/obj/hot_guest*
  rm -rf out/windows/data/hot_guest
}

# Each target has its own output folder. The engine compiles one target at a time (a machine's worth of work each);
# then all of them reload at once.
build_v1_linux linux-verification -verification out/linux-verification
build_v1_linux linux-tsan -tsan out/linux-tsan
command -v gcc >/dev/null 2>&1 && build_v1_linux linux-gcc "-cc gcc" out/linux
command -v wine >/dev/null 2>&1 && build_v1_windows

part() { # name, command...
  local name="$1"
  shift
  (failed=0; "$@" > "$TMP/$name.out" 2>&1; echo "$failed" > "$TMP/$name.failed") &
}
part linux-verification live_reload_linux linux-verification -verification out/linux-verification # ASan, UBSan, Vulkan validation
part linux-tsan live_reload_linux linux-tsan -tsan out/linux-tsan "EK_GPU=integrated VK_LOADER_LAYERS_DISABLE=*" # the audio callback's detach
command -v gcc >/dev/null 2>&1 && part linux-gcc live_reload_linux linux-gcc "-cc gcc" out/linux
command -v wine >/dev/null 2>&1 && part windows live_reload_windows # the DLL and PDB of the running version stay locked
wait
for f in "$TMP"/*.failed; do
  cat "${f%.failed}.out"
  failed=$((failed + $(cat "$f")))
done

[[ $failed == 0 ]] && echo "all hot reload checks passed"
exit "$failed"
