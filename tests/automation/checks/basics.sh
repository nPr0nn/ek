# Sourced by ../run.sh: the basics: drawing, time, text, keys, scripts, native Wayland, the game kit.

# 05: the same script gives the same pixels, on one lane, on 3 and on the default count
# (draw order is the program's, whichever lane recorded a draw).
i=0
for lanes in 1 3 "$ALL"; do
  i=$((i + 1))
  sed "s#SHOT#$TMP/shot$i.png#" tests/automation/05_shapes.ekin > "$TMP/05_$i.ekin"
  EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/05_$i.ekin" "$OUT/05_shapes" > "$TMP/05_$i.log" 2>&1
done
check "05 replay exits 0 after its last frame" "grep -q 'replay finished after frame 119' $TMP/05_1.log"
check "05 screenshots written" "[[ -s $TMP/shot1.png && -s $TMP/shot2.png && -s $TMP/shot3.png ]]"
check "05 replays on 1, 3 and all lanes, same pixels" "cmp -s $TMP/shot1.png $TMP/shot2.png && cmp -s $TMP/shot1.png $TMP/shot3.png"

# 08: sprites sorted by depth, a camera, a render target, a letterboxed canvas: the same on any lane count.
i=0
for lanes in 1 4 "$ALL"; do
  i=$((i + 1))
  sed -e "s#SHOT1#$TMP/s08a_$i.png#" -e "s#SHOT2#$TMP/s08b_$i.png#" tests/automation/08_sprites.ekin > "$TMP/08_$i.ekin"
  EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/08_$i.ekin" "$OUT/08_sprites" > "$TMP/08_$i.log" 2>&1
done
check "08 replay runs clean" "grep -q 'replay finished after frame 149' $TMP/08_1.log && ! grep -qiE 'error|validation' $TMP/08_1.log"
check "08 replays on 1, 4 and all lanes, same pixels" "[[ -s $TMP/s08a_1.png && -s $TMP/s08b_1.png ]] && cmp -s $TMP/s08a_1.png $TMP/s08a_2.png && cmp -s $TMP/s08a_1.png $TMP/s08a_3.png && cmp -s $TMP/s08b_1.png $TMP/s08b_2.png && cmp -s $TMP/s08b_1.png $TMP/s08b_3.png"
check "08 the camera moved and fit scaling letterboxed" "! cmp -s $TMP/s08a_1.png $TMP/s08b_1.png"

# 08 again with bindless textures off (EK_BINDLESS=0: 8 texture slots a batch, as on WebGPU): the same pixels.
sed -e "s#SHOT1#$TMP/s08a_slots.png#" -e "s#SHOT2#$TMP/s08b_slots.png#" tests/automation/08_sprites.ekin > "$TMP/08_slots.ekin"
EK_BINDLESS=0 EK_LANES=$ALL EK_HEADLESS=1 EK_REPLAY="$TMP/08_slots.ekin" "$OUT/08_sprites" > "$TMP/08_slots.log" 2>&1
check "08 bindless textures and 8 slots, same pixels" "[[ -s $TMP/s08a_slots.png ]] && cmp -s $TMP/s08a_1.png $TMP/s08a_slots.png && cmp -s $TMP/s08b_1.png $TMP/s08b_slots.png"

# 10: text (shaping, layout, the glyph atlas rasterized by whichever lane met a glyph first): the same on any lane count.
i=0
for lanes in 1 4 "$ALL"; do
  i=$((i + 1))
  sed -e "s#SHOT1#$TMP/s10_$i.png#" -e "s#SHOT2#$TMP/s10z_$i.png#" tests/automation/10_text.ekin > "$TMP/10_$i.ekin"
  EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/10_$i.ekin" "$OUT/10_text" > "$TMP/10_$i.log" 2>&1
done
check "10 replay runs clean" "grep -q 'replay finished after frame 41' $TMP/10_1.log && ! grep -qiE 'error|validation' $TMP/10_1.log"
check "10 replays on 1, 4 and all lanes, same pixels" "[[ -s $TMP/s10_1.png ]] && cmp -s $TMP/s10_1.png $TMP/s10_2.png && cmp -s $TMP/s10_1.png $TMP/s10_3.png"
check "10 the zoom page, same pixels on any lane count" "[[ -s $TMP/s10z_1.png ]] && cmp -s $TMP/s10z_1.png $TMP/s10z_2.png && cmp -s $TMP/s10z_1.png $TMP/s10z_3.png && ! cmp -s $TMP/s10_1.png $TMP/s10z_1.png"

# 05: record a replay, then replay the recording: same pixels again.
sed "s#SHOT#$TMP/shot3.png#" tests/automation/05_shapes.ekin > "$TMP/05_3.ekin"
EK_LANES=1 EK_HEADLESS=1 EK_REPLAY="$TMP/05_3.ekin" EK_RECORD="$TMP/rec.ekin" "$OUT/05_shapes" > /dev/null 2>&1
EK_LANES=1 EK_HEADLESS=1 EK_REPLAY="$TMP/rec.ekin" EK_SCREENSHOT="60:$TMP/shot4.png" "$OUT/05_shapes" > /dev/null 2>&1
check "05 recording of a replay replays the same" "cmp -s $TMP/shot3.png $TMP/shot4.png"

# 07: game time, the fixed step and the engine's generator repeat in a replay (draws on lane 0 only, so any lane count).
for i in 1 2; do
  sed "s#SHOT#$TMP/t07_$i.png#" tests/automation/07_timing.ekin > "$TMP/07_$i.ekin"
  EK_HEADLESS=1 EK_REPLAY="$TMP/07_$i.ekin" "$OUT/07_timing" > /dev/null 2>&1
done
check "07 two replays, same pixels (time, fixed step, random)" "[[ -s $TMP/t07_1.png ]] && cmp -s $TMP/t07_1.png $TMP/t07_2.png"
sed "s#SHOT#$TMP/t07_3.png#" tests/automation/07_timing.ekin > "$TMP/07_3.ekin"
EK_SEED=5 EK_HEADLESS=1 EK_REPLAY="$TMP/07_3.ekin" "$OUT/07_timing" > /dev/null 2>&1
check "07 another EK_SEED, other sparks" "! cmp -s $TMP/t07_1.png $TMP/t07_3.png"

# 03: a script types; the log shows what the snapshot made of it.
EK_HEADLESS=1 EK_REPLAY=tests/automation/03_keyboard.ekin "$OUT/03_keyboard" > "$TMP/03.log" 2>&1
status=$?
check "03 Shift+Esc in the script quits (status 0)" "[[ $status == 0 ]] && ! grep -q 'replay finished' $TMP/03.log"
check "03 text (from text lines; keys type nothing)" "grep -q \"text 'é' U+00E9\" $TMP/03.log && [[ \$(grep -c \"text '\" $TMP/03.log) == 1 ]]"
check "03 three taps in one frame" "grep -q 'D pressed 3 times within one frame' $TMP/03.log"
check "03 Caps Lock reaches the mods" "grep -q 'down E caps' $TMP/03.log"

# Native Wayland, on a headless Weston when it is installed (nothing shows): the default on a Wayland session; the
# window opens and presents, a replay gives the headless run's pixels, a scaled output doubles the window's pixels
# from the first frame, and libdecor draws the title bar where it is installed (Weston has no xdg-decoration), else
# ours does. RenderDoc's layer hides VK_KHR_wayland_surface (X11 would be picked), so it is off for these runs.
if command -v weston >/dev/null 2>&1; then
  wl_run() { # wl_run WESTON_ARGS -- CMD...: CMD against a fresh headless Weston
    local args=() sock="ek-check-$$"
    while [[ $1 != -- ]]; do args+=("$1"); shift; done
    shift
    weston --backend=headless --renderer=gl --socket=$sock --width=${WL_W:-1280} --height=${WL_H:-800} --idle-time=0 "${args[@]}" \
      > "$TMP/weston.log" 2>&1 &
    local pid=$!
    for _ in $(seq 100); do grep -q "launching '.*weston-desktop-shell'" "$TMP/weston.log" && break; sleep 0.1; done
    sleep 0.3
    WAYLAND_DISPLAY=$sock VK_LOADER_LAYERS_DISABLE='*renderdoc*' "$@"
    local status=$?
    kill $pid 2>/dev/null
    wait $pid 2>/dev/null
    return $status
  }
  sed "s#SHOT#$TMP/wl05.png#" tests/automation/05_shapes.ekin > "$TMP/wl05.ekin"
  EK_LANES=1 EK_REPLAY="$TMP/wl05.ekin" wl_run -- "$OUT/05_shapes" > "$TMP/wl05.log" 2>&1
  check "wayland: 05 opens a native window on Weston (the default) and its replay ends clean" "grep -q 'window system: wayland' $TMP/wl05.log && grep -q 'replay finished after frame 119' $TMP/wl05.log && ! grep -qiE 'error|validation|sanitizer' $TMP/wl05.log"
  check "wayland: the replay's pixels are the headless run's" "[[ -s $TMP/wl05.png ]] && cmp -s $TMP/wl05.png $TMP/shot1.png"
  # An output with room around the window (Weston's sizes are logical): one it would nearly fill shrinks it.
  WL_W=1600 WL_H=1000 EK_LANES=2 EK_QUIT_AFTER=30 wl_run --scale=2 -- "$OUT/05_shapes" > "$TMP/wl05s.log" 2>&1
  check "wayland: an output at scale 2 makes the window 2560x1440 from its first frame" "[[ \$(grep -m1 'swapchain ' $TMP/wl05s.log) == *'swapchain 2560x1440'* ]] && ! grep -qiE 'error|sanitizer' $TMP/wl05s.log"
  EK_LANES=2 EK_QUIT_AFTER=30 wl_run --scale=2 -- "$OUT/05_shapes" > "$TMP/wl05f.log" 2>&1
  check "wayland: a window that would fill its output (1280x800) opens at 90%, aspect kept" "grep -q 'window shrunk to 1152x648' $TMP/wl05f.log && [[ \$(grep -m1 'swapchain ' $TMP/wl05f.log) == *'swapchain 2304x1296'* ]]"
  if [[ -e /usr/lib/libdecor-0.so.0 || -e /usr/lib/x86_64-linux-gnu/libdecor-0.so.0 || -e /usr/lib64/libdecor-0.so.0 ]]; then
    check "wayland: libdecor draws the title bar where the compositor draws none" "grep -q 'title bar by libdecor' $TMP/wl05.log"
  fi
  EK_LIBDECOR=0 EK_LANES=2 EK_QUIT_AFTER=30 wl_run -- "$OUT/16_ui" > "$TMP/wl16.log" 2>&1
  check "wayland: without libdecor, our own title bar" "grep -q 'title bar by ek' $TMP/wl16.log && ! grep -qiE 'error|sanitizer' $TMP/wl16.log"
fi

# 35: the game kit: actions (bound again while it runs, and kept in a save), autotiled maps, sheet clips, particles, a
# trail, sounds placed in the world: the same pixels and sound on 1 and all lanes; the new binding jumps, the old doesn't.
i=0
for lanes in 1 "$ALL"; do
  i=$((i + 1))
  sed "s#SHOT#$TMP/s35_$i#" tests/automation/35_game_kit.ekin > "$TMP/35_$i.ekin"
  EK_SAVE_DIR="$TMP/saves35_$i" EK_AUDIO_DUMP="$TMP/35_$i.wav" EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/35_$i.ekin" "$OUT/35_game_kit" > "$TMP/35_$i.log" 2>&1
done
check "35 game kit runs clean" "grep -q 'replay finished after frame 190' $TMP/35_1.log && ! grep -qiE 'error|validation|sanitizer|warn' $TMP/35_1.log $TMP/35_2.log"
same35=1
for shot in a b c d e f; do [[ -s "$TMP/s35_1_$shot.png" ]] && cmp -s "$TMP/s35_1_$shot.png" "$TMP/s35_2_$shot.png" || same35=0; done
check "35 on 1 and all lanes: same pixels (every step) and sound" "[[ $same35 == 1 && -s $TMP/35_1.wav ]] && cmp -s $TMP/35_1.wav $TMP/35_2.wav"
check "35 the new binding is saved" "grep -q '^jump = key J' $TMP/saves35_1/bindings.txt"

# 37: a world: every system on 1 and all lanes, a station cloned from a prefab, a save, back in time, the save loaded.
i=0
for lanes in 1 "$ALL"; do
  i=$((i + 1))
  sed "s#SHOT#$TMP/s37_$i#" tests/automation/37_world.ekin > "$TMP/37_$i.ekin"
  EK_SAVE_DIR="$TMP/saves37_$i" EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/37_$i.ekin" "$OUT/37_world" > "$TMP/37_$i.log" 2>&1
done
check "37 a world runs clean" "grep -q 'back in time' $TMP/37_1.log && ! grep -qiE '\[error\]|validation|sanitizer|runtime error|warn' $TMP/37_1.log $TMP/37_2.log"
same37=1
for shot in a b c d; do [[ -s "$TMP/s37_1_$shot.png" ]] && cmp -s "$TMP/s37_1_$shot.png" "$TMP/s37_2_$shot.png" || same37=0; done
check "37 on 1 and all lanes: same pixels (a clone, a save, back in time, a load)" "[[ $same37 == 1 ]]"
check "37 what was saved is what loads" "[[ -n \$(grep -o 'saved: tick.*' $TMP/37_1.log) && \$(grep -o 'saved: tick.*' $TMP/37_1.log | cut -d: -f2) == \$(grep -o 'loaded: tick.*' $TMP/37_1.log | cut -d: -f2) ]]"

# A broken script fails the run.
printf '0 key_down A\n5 jump\n' > "$TMP/bad.ekin"
EK_HEADLESS=1 EK_REPLAY="$TMP/bad.ekin" "$OUT/05_shapes" > "$TMP/bad.log" 2>&1
status=$?
check "a bad script exits 1 and names the line" "[[ $status == 1 ]] && grep -q 'line 2: unknown command' $TMP/bad.log"
